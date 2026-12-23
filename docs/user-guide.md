# Authenticator user guide

The authenticator displays one-time sign-in codes (TOTP) offline. It stores
accounts in an encrypted vault on a MicroSD card.

> With the *Test root* firmware, use a disposable card and test accounts.
> [Test mode details](collection-setup.md#device-identity-and-test-mode)

## Create or unlock a vault

1. Insert a blank FAT32-formatted MicroSD card to create a vault.
2. Open **New collection**. Use **Change name** if you want to choose a
   name, then tap **Create collection**.
3. Choose a six-digit PIN and enter it again to confirm.
4. Keep the recovery key somewhere safe off the device. It appears once
   during setup. Check **I saved the recovery key** and tap **Finish setup**.

To open an existing vault, insert its card, enter your PIN on the
**Unlock vault** screen, and tap **Unlock**. If **Please wait…** appears,
the device continues automatically when the current operation finishes.

The vault name appears above the account list, for example **Vault: Personal**.
Scroll below the accounts to reach **Settings**, **Lock**, **Edit**, and
**Scan QR**.

## Recover your vault

On the PIN screen or on a replacement ESP32 with your MicroSD inserted,
tap **Recover vault**. Enter the 52 characters from your saved key and tap
**Done**, or tap **Scan recovery QR** and press the white shutter button.
Then enter and confirm a new six-digit PIN. Recovery keeps the
same accounts and key. The current vault opens on a single enrolled ESP32.
A backup made before recovery still has its previous access settings.

## Add an account

1. On the service you’re setting up, enable app-based two-factor
   authentication and display the setup QR code.
2. Tap **Scan QR** on the device. Center the QR code in the preview and tap
   the round white shutter.
3. Check the issuer and account name, then tap **Save account**.

If the QR code is hard to read, adjust the distance or tap the camera gear
to adjust exposure. You can also choose **Manual entry**, fill in the
account details, enter the Base32 key with **Enter secret**, then tap
**Review account** and **Save account**. **Account already exists** shows
the saved issuer and account name. [Public test QR codes](camera.md#validation)

## Use a code and manage accounts

- **View a code.** Tap an account to see its current code and countdown.
  Tap **Close** to return to the list.
- **Type a code over USB.** Connect the device to your computer with a data
  cable and unlock the vault. Focus the sign-in field on your computer,
  open the account on the device, and tap **Type**. The device enters the
  digits. Submit the form on your computer.
- **Edit or delete an account.** Tap **Edit** in the toolbar, then select the
  account. Review and save your changes, or tap the red trash icon and
  confirm deletion. Tap **Done** on the account list to exit edit mode.

Tap **Lock** to lock the vault. Removing the card, restarting the device,
or leaving it idle for 12 hours also ends the session.

## Set the UTC clock

Codes depend on the device clock. If you see **UTC unavailable** or a code
is rejected, compare the displayed UTC time with a reliable clock.

1. Open **Settings → System → Set UTC**.
2. Enter the 14 UTC digits in `YYYYMMDDhhmmss` order on the numeric keypad.
3. Tap **Save UTC**, then **Authenticator** to return to the vault and
   enter your PIN again.

If the countdown is about to end, wait for the next code before typing it.
If **Type** reports a disconnect, check the data cable and whether the
computer detects the device as a keyboard.

For firmware updates, follow the flashing steps in the README.
[Flash from VS Code](../README.md#flash-from-vs-code-in-wsl-through-windows-com6)
