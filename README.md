# Standalone authenticator firmware

Hardware bring-up for the **Waveshare ESP32-S3-Touch-LCD-3.5B (Type B)**.
The firmware runs an offline LVGL hardware validation application. Use a
test card and keep real credentials off the device.

[User guide](docs/user-guide.md) · [Security and production provisioning](SECURITY.md)

## Current security configuration

Keep the ESP32-S3 in its current configuration. **Do not program any
additional eFuses or flash the opt-in production profile onto this board.**
Use the regular or Test root build for development to preserve USB flashing
and JTAG debugging.

| Protection | Current status |
| --- | --- |
| Device HMAC key | A unique key is already programmed in `BLOCK_KEY0` as `HMAC_UP`. Read and write protection were verified. The regular firmware uses it for device-bound PIN unlock. The Test root build uses a public test key and is for disposable test data. |
| MicroSD vault | The firmware encrypts and authenticates vault snapshots, including the backup. The recovery key can reset the PIN or transfer access to another ESP32. |
| Secure Boot | Disabled at the last successful hardware check. |
| Flash and NVS encryption | Flash encryption was off at the last successful hardware check. The regular and Test root builds leave NVS encryption off. The separate production profile enables Release flash encryption, encrypted NVS and secure ROM download mode. Booting that profile would make permanent changes. |
| Signed firmware updates | MicroSD installation and automatic fallback are planned. This update path uses a signed image and two application slots and can be tested without programming eFuses. Hardware anti-rollback remains outside the current scope. |

See [VALIDATION.md](VALIDATION.md#production-profile-15) for the recorded
hardware check and [SECURITY.md](SECURITY.md) for the security design.

The regular firmware **v0.2.0**, built on **2026-12-28 at 20:35:07 UTC**,
was flashed over Windows COM6. Esptool verified the bootloader, partition
table and application writes. In **Settings → System**, the expected
status is **Protected HMAC**, **Flash encryption: Off** and **Secure Boot: Off**.
PIN unlock on this build still needs an on-device check.

## Build on Linux or WSL

Validated with Ubuntu 24.04, Git 2.43, Python 3.12, CMake 3.31.10, Ninja
1.13.2, ESP-IDF **v5.5.7** and Xtensa GCC 14.4.0. The component manifest
pins LVGL **8.4.0** to match Waveshare's LVGL 8 port. Keep
`dependencies.lock` in Git. The first build needs network access to the
Espressif component registry. Firmware operation requires no service.

For a fresh Ubuntu environment, install the prerequisites once. Skip this
block if the toolchain is already installed.

```bash
sudo apt-get update
sudo apt-get install git wget flex bison gperf python3 python3-pip python3-venv \
  cmake ninja-build ccache libffi-dev libssl-dev libusb-1.0-0 dfu-util
mkdir -p ~/esp
git clone --branch v5.5.7 --depth 1 --recursive --shallow-submodules \
  https://github.com/espressif/esp-idf.git ~/esp/esp-idf
~/esp/esp-idf/install.sh esp32s3
```

From the repository root, run the same wrapper as the VS Code tasks.
It loads `$IDF_PATH/export.sh`, defaulting to `~/esp/esp-idf/export.sh`.

```bash
./tools/idf.sh build
./tools/idf.sh size
```

Run the application lifecycle and worker queue tests on the host with
`./tools/test-session.sh`. Run the RFC TOTP and URI parser tests with
`./tools/test-totp.sh`. The latter compiles the Mbed TLS sources bundled
with the selected ESP-IDF checkout. Run `./tools/test-crypto.sh` for the
cryptography interoperability and failure tests. Run `./tools/test-vault.sh` for the encrypted vault format, account management, corruption and FAT32 transaction fault-injection tests. Run `./tools/test-collection.sh` for the PIN retry policy and recovery encoding. Run `./tools/test-scanner.sh` for the QR decoder at VGA and QVGA. Run `./tools/test-display.sh` for the landscape framebuffer and touch transform. Run `./tools/test-keyboard.sh` for the USB keyboard report sequence and cancellation tests. See [application architecture](docs/architecture.md)
for the state machine, worker queues, and cancellation contract.

CMake selects ESP32-S3. The build produces `build/authenticator.elf`,
`build/authenticator.bin`, a bootloader and a partition table. For a fresh
configuration, move any local `sdkconfig` aside and run
`./tools/idf.sh fullclean build`. Fullclean alone preserves sdkconfig.
The System tab and serial log show the firmware version from `version.txt`
and a UTC timestamp from the build machine. The timestamp refreshes on each
build, including an incremental build. To reproduce an image, set
`SOURCE_DATE_EPOCH` to the same Unix timestamp for each build. The project
uses ESP-IDF reproducible build settings and the generated GDB prefix map
for source paths.

## Flash and verify

The development flash procedures below replace the firmware and partition
table. Back up anything needed from the board first, and connect its native
USB-C port with a data cable.

### Flash the Test root build from VS Code in WSL through Windows COM6

1. Set up `build-test-root/sdkconfig` using the [test-root build instructions](docs/collection-setup.md#device-identity-and-test-mode).
   This build is for disposable test cards. If Windows Python is installed but
   esptool is missing, run `py -m pip install esptool==4.14.0` in Windows PowerShell.
2. Leave the board connected directly to Windows and close any serial monitor
   using COM6. If the board is acting as a keyboard or COM6 is absent, hold
   **BOOT**, briefly press and release **RESET**, then release **BOOT**. With
   the back of the board facing you and USB-C on the left, the buttons are
   **PWR**, **RESET**, and **BOOT** from left to right. [Waveshare board diagram](https://docs.waveshare.com/ESP32-S3-Touch-LCD-3.5B#onboard-resources)
3. Confirm COM6 appears as a USB Serial Device in Windows Device Manager.
   Keep the device available to Windows for this launch. If Windows assigns
   a different COM number, change the port argument in [`.vscode/launch.json`](.vscode/launch.json)
   or run `./tools/flash-windows.sh COM7` from WSL, substituting your port.
4. Open the repository in a VS Code **WSL** window. Open **Run and Debug**
   (`Ctrl+Shift+D`), select **Build and flash test firmware (Windows COM6)**,
   and press **F5** or click the green play button. It builds in WSL and
   uploads through Windows.
5. Wait for `Hash of data verified` and `Hard resetting via RTS pin` in the
   terminal. The board restarts. Open **Settings → System** to check the
   firmware build timestamp.

### Flash the regular build from Linux

Use this path when Linux owns the serial port. In WSL this requires attaching
the device to WSL. Substitute the actual port for `/dev/ttyACM0`.

```bash
./tools/idf.sh -p /dev/ttyACM0 flash monitor
```

Exit the monitor with `Ctrl+]`. If USB keyboard mode has taken over the
port, use the BOOT and RESET sequence above to restore serial mode before flashing.

### On-device checks

| Screen | Procedure and expected result |
| --- | --- |
| System | Check the firmware, ESP-IDF and LVGL versions. The RAM rows show free and total byte-addressable heap. The flash rows show detected chip capacity and the unpartitioned space after the last partition. |
| System | Check the AXP2101 battery detection, USB power-good status and reported battery state. Charge level is the PMU fuel gauge estimate when available. Use the supported battery and connector specified by Waveshare. |
| System | Scroll to the RTC. An unset or stopped clock shows UTC unavailable. Use **Set UTC** and enter 14 digits as `YYYYMMDDhhmmss` for a UTC date in 2000–2099. Verify that seconds advance and compare with an independent clock. |
| System | Tap **Save RTC checkpoint**, wait several seconds and restart. Expect **Retention Advanced by … s at boot**. Repeat after turning the board off and restoring power, leaving the documented RTC supply in place. Compare the elapsed time with an independent clock. |
| System | Wi-Fi should show 2.4 GHz / Off and Bluetooth LE / Off. These are capability and firmware state indicators. This application performs zero radio traffic. |
| MicroSD | Boot without a card and confirm it is unavailable. Insert a known-good FAT32 test card and expect **FAT32 ready** with plausible free and total capacity. Remove it and verify capacity and collection status disappear, then reinsert. **Check card** refreshes the filesystem inspection. |
| MicroSD | Tap **Run write and read test**. Expect **Pass** for Write + sync and Read + compare, then **OK** for cleanup. The test uses a new 512-byte temporary file, closes and reopens it, verifies its bytes and length, and removes it. Wait for the result before removing the card. |
| MicroSD | Tap **Run vault transaction test**. Expect **Vault transaction Pass** after verified creation, update and backup restore inside an isolated disposable directory. See [vault transactions](docs/vault-storage.md) for interruption tests and cleanup. |
| Screen | Tap **Display color test** and step through red, green, blue, white and black. Check orientation, color order, artifacts and stuck pixels. Tap black to return. |
| Screen | Move a finger to check X/Y. Coordinates use the landscape top-left origin (X 0–479, Y 0–319). In **Touch accuracy test**, tap five target centers. A hit is within 18 px of the center. The test reports the measured offset and total; an off-target tap leaves the current target selected. |
| Screen | Move the backlight slider through its 10–100% PWM range. Verify a visible brightness change with the panel still readable at the low end. |

The media monitor polls every 250 ms with a responsive card and every second without one. A one-second health deadline invalidates stale card sessions. Detection depends on SD bus responses because the socket switch is unwired. Rapid swaps between checks and commands already accepted by a card cannot be ruled out. Collection inspection checks the structure of the three known vault artifacts and performs no writes. It reports structurally valid files as needing unlock. During a transaction, successful worker-side card checks refresh the same health deadline.

### Collection setup and login

The firmware opens the authenticator screen. Select **Settings** to
access the hardware tests. The normal build requires the configured
protected HMAC root. For a disposable test card on an unprovisioned device,
use the explicit test-root variant documented in [collection setup](docs/collection-setup.md).
Neither the normal build nor the Test root build programs eFuses.

Use **Recover vault** with the saved QR or 52-character key to reset a PIN
or transfer the vault to a replacement ESP32. The current vault keeps one
authorized device and the same accounts. See [vault recovery](docs/collection-setup.md#recover-an-existing-vault-13).

### TOTP accounts

After PIN unlock, select **Scan QR → Manual entry** to provide the issuer,
account name and Base32 secret, then review and confirm. Tap an account
to open its code page, then tap **Type** to send the code over USB or
**Close** to return to the list. Select **Edit** in the toolbar below the
accounts to edit or delete an existing account.
Use **System → Set UTC** in Settings if the account list shows UTC
unavailable. See [account management](docs/accounts.md) for testing,
editing, deletion and clock behavior.

### Camera QR scanning

On the unlocked account list, tap **Scan QR** to view the fullscreen OV5640 camera,
center a TOTP setup QR and tap the round white shutter to decode one frame. If decoding
fails, adjust the view and capture again. Confirm the parsed account and save. The manual form
also offers VGA and QVGA scans. See [camera validation](docs/camera.md) for
the verified pin mapping, pinned dependencies, benchmark metrics and public
test QR URI.

### Crypto self-test

Open the **TOTP** tab, scroll down and tap **Crypto self-test**. It runs
on a background worker using public test fixtures. It tests the crypto
library and our key derivation and encryption interfaces without needing
an account, an encrypted vault, or a provisioned device key.

| Result | What it means |
| --- | --- |
| Crypto fixtures 14/14 | The PIN/device and recovery key derivation outputs match independent expected values. AES-256-GCM encryption matches a known answer. Decryption rejects altered ciphertext, tags, metadata and wrong keys. Provider failures are handled without returning usable output. |
| PIN benchmark OK, elapsed ms | Time taken on this ESP32-S3 to derive a device KEK at 100,000 PBKDF2-HMAC-SHA256 iterations using a public mock device root. This measurement helps choose a practical PIN work factor. The benchmark does not verify an actual user PIN. |
| RNG smoke test PASS | The ESP32 hardware entropy provider generated two different 32-byte buffers. This checks basic operation and is not a statistical entropy or security certification. |

The test does not write eFuses, create a vault, preserve a test key in
storage, or change the board's security configuration. The real protected
eFuse HMAC provider requires a separately provisioned test device. Only
test results and timings are logged. See [crypto implementation](docs/crypto.md)
for the algorithms, provider boundaries and host test command.

See [validation results](VALIDATION.md) for build evidence, capability sources
and pending physical tests.

The RTC needs continuous power to keep time. If USB is the only supply,
unplugging it can stop the clock even after you save a checkpoint. The
checkpoint records the last reference time in flash. The clock needs a
supported main battery or a compatible rechargeable RTC backup battery
to measure time while USB is disconnected. See the
[Waveshare board overview](https://docs.waveshare.com/ESP32-S3-Touch-LCD-3.5B)
for the battery connectors.

### VS Code

Open this folder in the Linux or WSL window with the recommended Espressif
ESP-IDF and Microsoft C/C++ extensions. Select the v5.5.7 installation
with **ESP-IDF: Select Current ESP-IDF Version** if it isn't detected.
Ctrl+Shift+B builds. **Tasks: Run Task** also offers Flash, Monitor, and
Flash and monitor. The tasks use IDF port detection. Set `ESPPORT` in the
environment before opening VS Code if multiple devices are attached.

For the one-click upload, follow [Flash from VS Code in WSL through Windows COM6](#flash-from-vs-code-in-wsl-through-windows-com6).

After flashing the matching build, stop the monitor, select **Attach
ESP32-S3 over USB JTAG**, and use F5 to attach
GDB via OpenOCD's `board/esp32s3-builtin.cfg`. The attach configuration
does not flash. Set a breakpoint in `try_target` and tap a touch target to test it.
IntelliSense uses `build/compile_commands.json`.

## Board wiring and memory

The [Type B overview](https://docs.waveshare.com/ESP32-S3-Touch-LCD-3.5B)
specifies ESP32-S3R8, 8 MiB PSRAM and 16 MiB external flash. Pin assignments
were checked against the [original schematic](https://files.waveshare.com/wiki/ESP32-S3-Touch-LCD-3.5B/ESP32-S3-Touch-LCD-3.5B-Schematic.pdf),
[revision 2.0 schematic](https://files.waveshare.com/wiki/ESP32-S3-Touch-LCD-3.5B/ESP32-S3-Touch-LCD-3.5B_V2.0.pdf)
and Waveshare's [07_lvgl_image_sd example](https://github.com/waveshareteam/ESP32-S3-Touch-LCD-3.5B/tree/3698bcafe6f6b331e45cd8a0d9d350ccc4e4f749/examples/esp-idf/07_lvgl_image_sd).
See its `components/esp_bsp/bsp_{display,i2c,touch,sdcard}.*` and
`main/main.cpp`. The panel register table in `components/board/panel_init.h`
comes from that revision's `bsp_display.c`.

| Signal | Connection |
| --- | --- |
| AXS15231B QSPI D0, D1, D2, D3 | GPIO 1, 2, 3, 4 respectively |
| SPI2 clock, CS, active-high backlight | GPIO 5, 12, 6 respectively |
| I²C0 SCL, SDA | GPIO 7, 8 respectively |
| LCD reset | TCA9554 at 0x20, EXIO1 low 100 ms then high 200 ms |
| Capacitive touch | AXS15231B at 0x3B, 400 kHz polling, no interrupt |
| SDMMC D0, CMD, CLK | GPIO 9, 10, 11 respectively, one-bit mode |
| SD CS / D3 | EXIO3, unused in one-bit SDMMC mode |
| Camera (OV5640) | D0–D7 GPIO 45, 47, 48, 46, 42, 40, 39, 21; XCLK 38; PCLK 41; VSYNC 17; HREF 18; PWDN EXIO0; SCCB on I²C0 |
| RTC and PMU | PCF85063A at 0x51, AXP2101 at 0x34 on I²C0 |

The logical LVGL screen is fixed at 480 × 320 landscape. The 40 MHz QSPI
driver rotates the full RGB565 frame from PSRAM into ten native 320 × 48
DMA strips. Touch coordinates use the inverse rotation. See [landscape
interface](docs/landscape.md) for the layout and validation procedure. Keep the first transfer at row zero. Driver
1.0.1~1 uses a continuation command for subsequent rows and takes
`false` to turn the panel on. Recheck both behaviors when upgrading.

Flash uses QIO at 80 MHz and octal PSRAM runs at 80 MHz. ESP-IDF may
report DIO for bootloader download before it enables QIO. The partition
table at 0x8000 reserves 24 KiB for NVS and 4 KiB for PHY data, then one
4 MiB factory app at 0x10000. Remaining flash is unallocated. This is a
development layout with no OTA slots or secret partition.

## Architecture and future work

- `main/` sequences startup and owns the LVGL loop.
- `components/board/` owns pins, buses, panel, touch, camera, display buffers and timing.
- `components/ui/` renders diagnostics and handles LVGL events.
- `components/storage/` runs card checks, verifies and commits encrypted snapshots in a single storage worker, and stores the RTC diagnostic checkpoint in NVS. See [vault transactions](docs/vault-storage.md).
- `components/scanner/` handles grayscale preview and bounded QR decoding on the camera worker. See [camera](docs/camera.md).
- `components/totp/` implements strict account provisioning and RFC TOTP generation.
- `components/crypto/` provides AES-GCM, key derivation, entropy and device HMAC adapters. See [cryptography](docs/crypto.md).
- `components/collection/` coordinates setup, unlock, recovery and worker-owned buffers. See [collection setup](docs/collection-setup.md).
- `components/vault/` implements the authenticated V1 snapshot codec, device and recovery slots, and encrypted account payload. See [vault format](docs/vault-format.md).

The following features are **design work only** and require separate review.

- Add an explicit backup confirmation flow for interrupted MicroSD transactions.
- Design authenticated time synchronization and evaluate offline RTC drift
  and clock trust before showing codes.
- Add signed firmware installation from MicroSD with automatic fallback.
  Keep permanent hardware security changes outside the current scope.
