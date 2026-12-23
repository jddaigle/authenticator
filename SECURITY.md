# Security architecture and provisioning

This firmware is an offline TOTP authenticator for the Waveshare ESP32-S3-Touch-LCD-3.5B Type B. It keeps its radios off and stores accounts on a removable FAT32 MicroSD card.

## What each protection covers

| Protection | Purpose and scope |
| --- | --- |
| Encrypted MicroSD vault | Mbed TLS AES-256-GCM encrypts account names and TOTP secrets. An authenticated manifest binds the snapshot and its credential slots. The vault uses independent random data and recovery keys. |
| Device-bound unlock | The six-digit PIN, a slot-specific salt and the ESP32-S3 hardware HMAC contribute to the device unlock key. The HMAC root is a unique 256-bit secret in a read- and write-protected `HMAC_UP` eFuse block. The ESP32 public device ID selects the slot. The PIN and device root are required for that slot. |
| Recovery | The 52-character recovery key can unlock the vault without the old device or PIN. The firmware verifies the key and the new credential before committing the replacement. The current snapshot authorizes one ESP32. A previous snapshot retains its original accounts and credentials. |
| Session and retries | Retry metadata is persisted and bounded per vault and per device. Lock, removal, reset, or 12 hours of inactivity ends access. Card and session epochs reject stale worker results. Sensitive buffers are cleared when their owners release them. |
| TOTP and USB | Codes require an unlocked vault, a usable card and valid UTC. Tap **Type** to send digits to the focused USB host. An unlocked screen and a host receiving a code are part of the trust boundary. |
| Internal flash | The opt-in production profile enables ESP-IDF Release-mode flash encryption for the bootloader, partition table and application. NVS encryption separately protects retry metadata and RTC checkpoints, with its keys stored in the flash-encrypted `nvs_keys` partition. |
| Firmware authenticity | Secure Boot is disabled in the current profiles. Flash encryption provides confidentiality at rest. It does not verify a signing identity or replace Secure Boot. |

The six-digit PIN is a short user credential. Use the hardware root and normal retry controls together. Control access to the running device and its USB host. FAT32 rotation retains one previous encrypted snapshot on the card, so keep a separate encrypted backup if the vault matters. Authenticated old snapshots can still be replayed. FAT32, the card controller and sudden power loss limit durability. The product does not offer hardware-backed rollback prevention.

See [cryptographic providers](docs/crypto.md), [vault format](docs/vault-format.md), [vault transactions](docs/vault-storage.md), [session architecture](docs/architecture.md) and [account controls](docs/accounts.md).

## Development and production builds

The default build keeps flash encryption and Secure Boot disabled and expects a provisioned device root for vault access. The explicit **Test root** build uses a known public fixture and a distinct device identity. Use test accounts and a disposable card with that build. Create a fresh vault under the hardware root for real accounts. Old test snapshots retain their test credentials.

Build the production profile into its own directory. The following command builds only.

```bash
./tools/idf.sh -B build-production \
  -D SDKCONFIG="$PWD/build-production/sdkconfig" \
  -D 'SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.production' build
```

The production partition table keeps the factory app at `0x10000` and gives encrypted NVS a separate, fresh range. It does not migrate the earlier development retry or clock checkpoint metadata. Setup requires a valid UTC clock before displaying codes. Set UTC manually in **Settings → System** if needed.

## Provisioning a production board

**Booting this profile on an unencrypted board programs permanent eFuses.** Complete the following checks before it boots.

1. Disconnect the test MicroSD, confirm the physical target, and use stable power. Enter the ROM loader with **hold BOOT → tap RESET → release BOOT**. For initial inspection, use the ESP-IDF environment or esptool 4.14.0 on the host that owns the serial port. For example, with the pinned Python environment active:

   ```bash
   python -m espefuse --chip esp32s3 --port /dev/ttyACM0 summary \
     KEY_PURPOSE_0 RD_DIS SECURE_BOOT_EN SPI_BOOT_CRYPT_CNT \
     DIS_DOWNLOAD_MANUAL_ENCRYPT ENABLE_SECURITY_DOWNLOAD
   ```

   This reads eFuse metadata. Verify in the local provisioning session that the selected HMAC block is unused and writable, the flash-encryption state is appropriate for first boot, and the board matches the intended target. Handle an existing protected HMAC key or encrypted board as a separate case. Avoid raw eFuse dumps and publishing hardware identifiers or key material.
2. Provision one fresh, uniformly random 32-byte HMAC root in `BLOCK_KEY0` with purpose `HMAC_UP`, matching `CONFIG_AUTHENTICATOR_HMAC_KEY_INDEX=0`. Use Espressif's `burn_key` command with its normal read/write protections and interactive confirmation. Generate the key on a trusted host and keep any transient key file outside the repository. Verify afterward that the purpose is `HMAC_UP` and the block is both read- and write-protected. The firmware will otherwise refuse device-bound vault access. The HMAC root is separate from the flash-encryption and vault-recovery keys.
3. Decide how to update the board before activating Release mode. This app has no OTA updater. An ESP32-generated flash key means there is no host key for preparing later serial updates. To retain offline updates, arrange a dedicated flash key for this board, signed-off offline custody of that key, and a verified route for writing ciphertext over the ROM downloader. The production profile selects secure ROM download mode and disables the normal plaintext update path. Later local updates require ciphertext prepared for the correct key, partition address and chip. Use Espressif's host-generated key and encrypted update procedures if adopting the offline-key route.
4. Confirm that `build-production/sdkconfig` selects Release flash encryption, secure ROM download mode, the production partition table and the intended HMAC index. Flash the complete profile only after deciding the update policy. Allow the first boot to finish without cutting power. Release mode locks flash encryption and disables JTAG. The normal development flash action is unsuitable for the encrypted device.
5. In **Settings → System**, verify **Protected HMAC**, **Flash encryption: On**, and the expected Secure Boot status. Check the ROM's `get_security_info` output through the available download interface. Reboot with a fresh FAT32 test card. Create a vault, retain the recovery key offline, add a public test account, and verify PIN unlock, code display, USB typing and recovery. Record the firmware build and test results without documenting credentials.

For a future signed release, plan Secure Boot v2 signing keys and their offline storage, a way to deliver signed updates, and a tested recovery procedure. Treat signing and flash-encryption keys as separate assets. First validate the complete path on a designated board. Provisioning order and the eFuse read-protection lock matter when enabling both features.

[Espressif HMAC documentation](https://docs.espressif.com/projects/esp-idf/en/release-v5.5/esp32s3/api-reference/peripherals/hmac.html), [espefuse key provisioning](https://docs.espressif.com/projects/esptool/en/latest/esp32s3/espefuse/burn-key-cmd.html), [ESP32-S3 flash encryption](https://docs.espressif.com/projects/esp-idf/en/release-v5.5/esp32s3/security/flash-encryption.html), [Secure Boot v2](https://docs.espressif.com/projects/esp-idf/en/release-v5.5/esp32s3/security/secure-boot-v2.html).
