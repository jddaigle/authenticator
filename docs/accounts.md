# TOTP account management (#14)

The authenticator now opens the account list after a verified PIN unlock or
initial collection creation. One FAT32 card contains one encrypted collection
with up to 256 accounts. The list displays issuer, account name, live code
and seconds remaining. Accounts appear in two landscape columns in a single
continuous scrolling list with a fixed toolbar. The UI reuses up to eight
cards as the list scrolls, keeping memory requirements bounded for the full
256-account collection. Long names remain accessible by opening the account.

## Add and edit

Tap **Scan QR → Manual entry**, enter an optional issuer and required account name,
choose SHA1, SHA256 or SHA512, six or eight digits and a period from 15 to
120 seconds. Defaults are SHA1, six digits and 30 seconds. Tap **Enter secret**
and enter the Base32 characters on the dedicated masked keypad. It displays
only the number of characters entered. The existing strict manual TOTP
parser validates fields, Base32 and parameters. Review the account and tap
**Save account** to commit it.

Tap an account row to edit it. The existing secret is retained by default
and its bytes are never shown. Choose **Replace secret** explicitly to enter
a replacement. A stable random account ID survives metadata and secret
changes. Duplicate issuer/account identities are rejected, including on
edit. An account can be deleted only after selecting the red trash icon
and confirming the named account in the deletion screen.

The unlocked list also offers [camera QR scanning](camera.md). A valid TOTP
QR populates the confirmation screen, while unsupported or unavailable camera
input has a manual fallback. Device access management remains deferred.

## Verified storage

The collection coordinator holds the authenticated account model and DEK for
the unlocked session. Worker results transfer ownership of a decoded model
only after the snapshot has been authenticated. An edit builds a separate
candidate model, leaving the displayed model untouched. The storage worker
reads the current file and checks its exact previously authenticated manifest,
serializes and encrypts the updated payload, and uses the existing three-file
[transaction protocol](vault-storage.md). Slot bytes and unaffected account
IDs are preserved. The new model replaces the old session model only after
successful verified promotion. A failure clears the authenticated session
and reports a storage error. A cancelled or stale result cannot replace
the visible model; re-unlock to inspect the actual committed state.

Sensitive buffers, the account model, pending draft, DEK and code caches are
cleared on lock, removal or cancellation. The UI receives account metadata
and temporary displayed codes, never stored secret bytes. Manual secret
entry uses a bounded dedicated buffer rather than the ordinary text keyboard.
Account names, code values and secrets are excluded from logs.

## UTC and code display

Each visible row uses the same sampled PCF85063 UTC value. The existing RTC
driver checks communication, oscillator-stop state and calendar validity.
The UI samples every 250 ms while the authenticator is visible. The existing
RFC 6238 TOTP engine recalculates codes only when an account's counter or
payload revision changes, and calculates countdowns from the same UTC
second. Clock errors suppress all codes and clear caches; card removal and
lock also clear the displayed codes.

The RTC is a manually maintained offline clock. A running valid calendar does
not establish independent accuracy. Use **Settings → System → Set UTC**
to set the current UTC date and time. Returning to the authenticator requires
PIN unlock. Account add/edit/delete operations remain available with an
invalid clock. Trusted time synchronization, drift assessment and advanced
RTC persistence work stay deferred under #6.

## Test procedure

Use the explicit test-root firmware and a disposable test card until production
key provisioning is completed. Do not enter live account secrets in that build.

1. Unlock a collection created by #12. Verify the empty state or previous
   accounts appear. Tap **Scan QR → Manual entry**.
2. Enter issuer `Example`, account `demo`, public test secret
   `JBSWY3DPEHPK3PXP`, SHA1, six digits, 30 seconds. Review and save.
   Verify the number and countdown update when UTC is valid.
3. Lock and re-unlock. Reboot or remove/reinsert the card, then unlock again.
   Verify the account is still present and the code follows the RTC.
4. Attempt to add the same issuer and account name. Expect duplicate rejection
   without changing the saved account.
5. Edit the account name or period while retaining its existing secret. Save,
   unlock again and verify the edit persisted. Select explicit secret
   replacement and verify the resulting code changes.
6. Tap the red trash icon, cancel the confirmation, and verify the account remains.
   Repeat and confirm deletion. The previous encrypted snapshot remains
   available as the backup.
7. Check that lock, card removal and invalid RTC hide codes. With invalid UTC,
   verify account management still works. On a test card, interrupt a save
   and verify that the firmware never reports an unverified commit as success.
8. Add the eight public QR fixtures, scroll past the sixth account and back
   to the top, and verify that names, live codes and edit actions match each
   account. Check that the Settings, Lock and Scan QR toolbar stays visible.

Run `./tools/test-vault.sh` for account model add/edit/delete, duplicate and
malformed input rejection, explicit secret replacement, stable IDs, encrypted
round-trip and RFC code/clock access checks. The existing repository
fault-injection suite checks interrupted writes. Run
`./tools/test-session.sh` for state, cancellation and idle-lock behavior,
including management while the clock is invalid. Run
`./tools/test-totp.sh`, `./tools/test-crypto.sh` and
`./tools/test-collection.sh` for existing regression coverage.

Test report: all host suites passed. Both ESP-IDF hardware-root and test-root
firmware variants compiled successfully. The test-root firmware was flashed
and the operator confirmed the account workflow worked. Individual edit,
delete, clock-loss and power-loss test outcomes were not recorded.
