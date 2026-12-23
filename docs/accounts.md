# TOTP account management (#14)

The authenticator now opens the account list after a verified PIN unlock or
initial collection creation. One FAT32 card contains one encrypted collection
with up to 256 accounts. A centered title shows the vault name above the
scrolling list. Account cards display issuer, account name and seconds
remaining in two compact landscape columns. The toolbar sits below the last
account. The UI reuses up to ten cards as the list scrolls, keeping memory requirements bounded for the full
256-account collection. Long names remain accessible by opening the account.

## Add and edit

Tap **Scan QR → Manual entry**, enter an optional issuer and required account name,
choose SHA1, SHA256 or SHA512, six or eight digits and a period from 15 to
120 seconds. Defaults are SHA1, six digits and 30 seconds. Tap **Enter secret**
and enter the Base32 characters on the dedicated masked keypad. It displays
only the number of characters entered. The existing strict manual TOTP
parser validates fields, Base32 and parameters. Review the account and tap
**Save account** to commit it.

Tap **Edit** in the toolbar, then tap an account row to edit it. Select
**Done** to exit edit mode. The existing secret is retained by default
and its bytes are never shown. Choose **Replace secret** explicitly to enter
a replacement. A stable random account ID survives metadata and secret
changes. Duplicate issuer/account identities are rejected, including on
edit. An account can be deleted only after selecting the red trash icon
and confirming the named account in the deletion screen.

The unlocked list also offers [camera QR scanning](camera.md). A valid TOTP
QR populates the confirmation screen, while unsupported or unavailable camera
input has a manual fallback. Device access management remains deferred.

## USB keyboard (#16)

In normal mode, tap any part of an account card to open a dedicated code
page with its issuer, account name, current TOTP code and countdown.
The page displays the current code through rollover. Tap **Type** to send
the six or eight digits into the focused field on the USB host, or **Close**
to return to the account list. Opening the page never sends keyboard input.
No Enter key is sent. Edit mode opens the editor instead and never queues
keyboard input. A disconnected host still permits viewing the code.

The Type B USB-C data lines connect to ESP32-S3 GPIO20 (D+) and GPIO19
(D−), as shown in the [pinned Waveshare schematics](camera.md#board-verification).
The keyboard uses Espressif's `esp_tinyusb` 2.2.1 and the TinyUSB HID class,
as in the [ESP-IDF USB device example](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32s3/api-reference/peripherals/usb_device.html).
The component starts when the normal account list is opened. The ESP32-S3
internal USB PHY switches from USB Serial/JTAG to USB OTG, so the device
enumerates as a keyboard and the serial/JTAG connection disappears until
reset. The initial validation uses USB bus power. No external VBUS monitor
GPIO was identified for self-powered USB operation on this board.

Each explicit tap of **Type** computes a fresh code using the RTC. The keyboard sends
separate key-press and release reports in the main loop. Input is cancelled
on lock, removal, navigation, invalid time, edit mode, disconnect or expiry.
The last second of a TOTP period is reserved for rollover instead of
starting a new transmission. The host must have its intended input field
focused and a keyboard layout that maps the top-row digit keys to digits.
The queue and temporary display buffers are cleared on cancellation.

### Physical keyboard test

1. Connect the USB-powered board, unlock a disposable test collection and
   wait for the host to recognize the TOTP Keyboard. On WSL, the keyboard
   may re-enumerate on Windows after USB Serial/JTAG disconnects.
2. Open a local text editor and focus an empty document. Tap a card in
   either column. Verify the code page opens without sending any input.
   With at least two seconds remaining, tap **Type** and verify the digits
   match the displayed code without Enter.
3. Verify the code and countdown update at rollover. Tap **Close** and
   verify the list displays only account metadata and countdowns. Tap **Edit**, select the same account
   and confirm its editor opens without typing. Tap **Done** and repeat.
4. Test six- and eight-digit accounts, repeated digits, lock, removal and
   invalid RTC. Reset the board before reflashing through USB Serial/JTAG.
   Hold BOOT while pressing RESET if the flash port needs to be recovered.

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
   to the top, and verify that names, countdowns and edit actions match each
   account. Check that the vault title stays visible and that the toolbar
   is reachable below the final account.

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
