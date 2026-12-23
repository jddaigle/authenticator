# Collection setup and PIN unlock (#12)

The firmware opens the authenticator screen at boot. The **Settings**
button returns to the original hardware test dashboard. An **Authenticator**
button on its System tab returns to the application. Leaving the application
locks the collection and clears sensitive state.

## Device identity and test mode

Regular builds require the configured protected ESP32-S3 HMAC_UP key block
(`CONFIG_AUTHENTICATOR_HMAC_KEY_INDEX`, default 0). The provider verifies
purpose and read/write protection before permitting setup or PIN unlock.
Nothing provisions eFuses at startup. The public 16-byte lookup identifier is
the first 16 bytes of SHA-256 of ASCII `TOTP-DEVICE-ID-v1` followed by the
six-byte factory MAC. The identifier is public and GCM authenticates slot
metadata. Keep the configured HMAC block stable. See the
[ESP-IDF HMAC reference](https://docs.espressif.com/projects/esp-idf/en/release-v5.5/esp32s3/api-reference/peripherals/hmac.html).

For development on an unprovisioned board, explicitly configure
`CONFIG_AUTHENTICATOR_TEST_ROOT=y`. This build always uses a public
synthetic mock HMAC root and a separate identifier domain
`TOTP-TEST-DEVICE-ID-v1`. Settings → System identifies the test root mode.
It can exercise the full setup and login workflow using a
test FAT32 card. Never enroll real TOTP secrets in this build. The setting
defaults to off and there is no automatic fallback from the protected root
to the public fixture. The test and hardware modes use separate retry
namespaces in NVS.

To build the explicit test variant while preserving the normal local
sdkconfig, run from the repository root:

```bash
mkdir -p build-test-root
cp sdkconfig build-test-root/sdkconfig
sed -i 's/^# CONFIG_AUTHENTICATOR_TEST_ROOT is not set$/CONFIG_AUTHENTICATOR_TEST_ROOT=y/' build-test-root/sdkconfig
./tools/idf.sh -B build-test-root -D SDKCONFIG="$PWD/build-test-root/sdkconfig" build
```

Flash that variant specifically when ready to test on a disposable card:

```bash
./tools/idf.sh -B build-test-root -D SDKCONFIG="$PWD/build-test-root/sdkconfig" -p /dev/ttyACM0 flash
```

The normal `./tools/idf.sh build` uses the hardware-root configuration.
Neither development build changes eFuses, Secure Boot or flash encryption.
The separate opt-in production profile is documented in [SECURITY.md](../SECURITY.md).

## New collection

1. Insert a readable blank FAT32 test card. A malformed or existing vault,
   backup or staging file blocks blank-card initialization. The firmware
   performs no automatic formatting.
2. Open **New collection**, optionally select **Change name** (default
   Personal), and tap **Create collection**.
3. Enter and confirm a six-digit PIN using the masked numeric pad beside the
   PIN display in landscape.
   Mismatched entries clear both PINs and prompt for retry.
4. The KDF worker constructs an encrypted snapshot in RAM, with random
   independent vault ID, DEK, recovery key, salts and nonces. No file is
   written at this step. The recovery key is shown once as 52 uppercase
   unpadded Base32 characters in groups of four, and as a scannable QR.
   The QR encodes `totpvault-recovery:v1:<32 lowercase hex ID>:<52 uppercase
   Base32 key>`. The QR uses the bundled Nayuki encoder with medium error
   correction, fixed version 7, four-pixel modules and a four-module
   quiet zone.
5. Check **I saved the recovery key** and tap **Finish setup**. A storage
   worker verifies the prepared snapshot and commits it through the
   [three-file repository](vault-storage.md). The user can cancel up to the
   acknowledgement. The initial save refuses any existing vault artifacts.
6. Expect **Collection unlocked** with zero accounts. Only the verified
   commit authorizes the new session.

The recovery key is external to the vault. Acknowledgement clears its
screen representation, QR scratch and key buffers. Removal and cancellation
also clear pending input, prepared snapshot and DEK. The PIN is held only
in the main-task masked keypad buffers and bounded worker requests.
No credentials are logged or written to NVS. The optional name is
encrypted inside the vault.

## Recover an existing vault (#13)

On the unlock screen, choose **Recover vault**. An unregistered ESP32 offers
the same action when it detects the card. Enter the 52 saved characters
and tap **Done**, or tap **Scan recovery QR** and use the white shutter
button. Manual entry shows the characters in groups of four. The scan
checks that the QR identifies the inserted vault. After the key is verified,
enter and confirm a six-digit PIN. The app unlocks only after verifying the
new credential and saving the updated vault to the same card.

The new PIN replaces the previous PIN on the same board. On a replacement
board, recovery transfers access to that board and replaces the old device
credential in the current vault. The vault supports one enrolled device in
this flow. The accounts and recovery key stay the same. Older snapshots
retain the credentials they had when saved, including the automatically
rotated backup.


## Unlock and limits

On insertion, the storage worker inspects the current file and its public
device-slot lookup. A missing matching slot displays recovery required.
Invalid framing or an ambiguous interrupted transaction displays a vault
review state. The recovery flow applies to a readable current vault.

On **Unlock**, the storage lane rereads the current snapshot. The encrypted
file is transferred by explicit ownership to the KDF worker, tied to the
card and session epochs. The KDF worker verifies the slot, manifest, GCM
payload and account schema. The PIN guess is charged to persistent retry
state before KDF starts. A wrong PIN and an unauthenticated damaged slot
remain indistinguishable. Once the slot unwraps successfully, manifest or
payload integrity failure is reported as a damaged vault. A successful
login transfers the authenticated account model and DEK to the session. The
plaintext payload scratch is cleared. The [account list](accounts.md) uses
the TOTP engine only while the session and RTC are valid.

The existing storage monitor continues health checks while the KDF lane
runs. If a health check or earlier operation still holds a worker, the
firmware waits and starts the confirmed unlock, setup or save automatically.
The pending action belongs to the current card and session. The worker
transfer is cleared on cancellation, lock and removal,
or released by its owning worker if already taken. Epoch checks discard
stale results. A 12-hour inactivity timeout and the **Lock** button clear
the authenticated session. Restarting or powering off the device also requires
PIN authentication on the next boot. An invalid RTC keeps code display disabled. The account list uses the
existing RTC validity check and manual UTC setting; advanced clock-trust
work remains deferred.

## Retry policy

NVS holds one versioned bounded record with eight per-vault public IDs,
their saturated attempt counts, a bounded replacement cursor, and one
global attempt count. Each attempted PIN is pessimistically counted and
committed before any derivation. Failure to read or persist policy prevents
unlock. A verified login clears that vault's count and the global count;
unrelated per-vault counts are preserved.

- The fifth consecutive charged attempt triggers a 30-second delay for
  that vault. Delays double to a five-minute cap.
- The tenth consecutive charged attempt across vaults starts the same
  global delay progression. This limits abuse by rotating untrusted
  header IDs.
- Counts saturate at 14. The bounded table reuses empty slots and evicts an
  expired entry only when full. Entries with active cooldowns are retained.
  The global count covers attempts after eviction.
- The running deadlines use monotonic time and persist in RAM across card
  removal/reinsertion. On reboot, a persisted count reapplies the full
  corresponding cooldown. This deliberately avoids relying on untrusted RTC
  continuity. Cancelling an already charged attempt does not refund it.

The record contains no PINs or cryptographic keys. Persistent delay is
committed with NVS rather than relying on a pending in-memory update.
See the [ESP-IDF NVS reference](https://docs.espressif.com/projects/esp-idf/en/release-v5.5/esp32s3/api-reference/storage/nvs_flash.html).
The policy limits normal firmware attempts. Resetting NVS, replacing
firmware or compromising the running hardware can circumvent local
throttling. Secure boot and flash encryption remain disabled in development.

## Validation

Run `./tools/test-collection.sh` to check deterministic retry thresholds,
cap, restart behavior, ID rotation, corrupt persisted records and canonical
recovery encoding against an independent Base32 vector. Run
`./tools/test-session.sh` and `./tools/test-vault.sh` for existing session,
worker, snapshot and transaction coverage.

On a disposable card with the explicit test-root build:

- Cancel or remove the card on PIN entry and recovery display. Confirm the
  card has no vault artifacts from a cancelled setup.
- Create a collection, confirm the PIN, scan the recovery QR offline,
  acknowledge and verify the successful save.
- Lock, enter a wrong PIN and then the correct PIN. Remove and reinsert the
  card and confirm the unlocked status is cleared.
- Enter five incorrect PINs, observe the initial retry delay and restart
  the device. The full delay must reappear. Remove/reinsert during that
  delay and confirm the remaining time continues.
- Initialize a second blank test card. Confirm independent vault IDs and
  recovery keys. Existing files on the first card remain intact.
- Verify inactivity lock after 12 hours and return to Settings.

Test report: all collection, session, worker, vault, transaction, crypto and TOTP
host suites passed. Both the hardware-root and explicit test-root ESP-IDF
5.5.7 builds compiled successfully, with 84% of the application partition
available. The test-root build was flashed to the Waveshare Type B; the
operator confirmed the collection setup and PIN workflow worked. Individual
QR scan, restart cooldown and removal test results were not recorded. Protected-root
provisioning, recovery import, account editing and release hardening remain
future work.
