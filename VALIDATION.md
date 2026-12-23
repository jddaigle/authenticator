# Hardware validation results

## Hardware diagnostic checklist (#1)

The project owner confirmed that the full on-device diagnostic checklist
was tested on the Waveshare ESP32-S3-Touch-LCD-3.5B Type B.

| Check | Recorded result |
| --- | --- |
| Display and touch | The owner confirmed the color, landscape orientation and touch accuracy checks were completed. |
| Backlight | The owner confirmed the brightness slider check was completed. |
| MicroSD | The owner confirmed the FAT32 and read/write diagnostics. The follow-up testing is tracked in [#4](https://github.com/jddaigle/authenticator/issues/4). |
| Battery and USB power | The owner confirmed this check was completed. Battery readings and the supply configuration were not reported. |
| RTC | The owner confirmed the retention check was completed. An earlier unplug test reset the time with the backup supply unconfirmed. The follow-up supply configuration, elapsed time and RTC reading were not reported. |
| Wi-Fi and Bluetooth | The checklist verifies the offline status. The firmware leaves both radios off. |

## Initial bring-up

Firmware v0.2.0 was built and flashed on December 20, 2026 with
ESP-IDF v5.5.7 and LVGL 8.4.0. The application image is 586,080 bytes and
the 4 MiB factory partition has 86% free.

| Check | Result |
| --- | --- |
| ESP-IDF build, link and partition size check | Passed. A clean build from tracked defaults produced a byte-for-byte match with the workspace build. |
| Host LVGL smoke test with simulated board readings and pointer input | Passed. Exercised rendering, tabs, date validation and checkpoint save, SD result display, five color fills, touch hits and misses, and the brightness control. |
| USB enumeration and flash | Passed via USBIPD and WSL `/dev/ttyACM0`. Esptool verified the bootloader, partition table and application writes. |
| Boot and memory | Passed. The boot log confirmed firmware v0.2.0, 16 MiB QIO flash, 8 MiB PSRAM and a passing PSRAM memory test. |
| Display and touch | LCD initialization passed in the boot log. Visual checks for colors and orientation and physical touch checks are pending. |
| Backlight | Pending physical verification of brightness across the slider range. |
| MicroSD | The initial probe reported `ESP_ERR_TIMEOUT`; the app continued booting. Card presence during this run was unconfirmed. Checks with a known-good FAT32 card and the write/read/cleanup cycle are pending. |
| PMU | Pending comparison of USB power and battery states against the actual supplies connected to the board. |
| RTC | The tester reported that time was lost after disconnecting power. Backup supply during that test is unconfirmed. Retention across a power cycle with a verified backup supply remains pending. |
| Wi-Fi and Bluetooth | Capability verified in board documentation. Firmware keeps both radios off. RF operation was outside this offline check. |

The first boot exposed a backlight PWM startup failure. Updating duty with
`ledc_set_duty` and `ledc_update_duty` fixed the reset loop. After reflashing,
the app reached its diagnostics and ran without a reset during the 12-second
serial check.

The on-device procedure is in [README.md](README.md). The hardware checklist
above records the project owner's subsequent confirmation.

## Application lifecycle and worker coordination

- `./tools/test-session.sh` passed the session reducer, worker queue and
  main-task controller tests. The worker tests use a host FreeRTOS shim.
- A clean ESP-IDF build from the tracked defaults passed. The application image
  was 592,960 bytes, with 86% of the factory partition free.
- Flashed the lifecycle build through WSL on `/dev/ttyACM0`. Esptool
  verified all three writes, and the boot log matched the build's ELF hash.
  The app initialized the LCD and completed the MicroSD worker's mount,
  capacity query and unmount successfully. No unexpected reset occurred
  in the 12-second serial check.
- The on-demand MicroSD write test, on-screen responsiveness and physical
  removal timing were outside this boot check. The RTC checkpoint reported
  that the time was lost or changed.
- A follow-up build added the UTC build stamp shown on the System tab.
  The serial log verified firmware 0.2.0 built at 2026-12-21 03:53:47 UTC.
  The tester reported that the on-device diagnostic checklist passed on
  this build. RTC retention across complete power loss remains a separate
  check with a verified backup supply.

## Board capabilities and limitations

- The Type B board has a 320 × 480 capacitive screen driven by the AXS15231B,
  16 MiB NOR flash, 8 MiB PSRAM, a MicroSD slot, 2.4 GHz Wi-Fi and Bluetooth 5 LE.
  The hardware lacks Bluetooth Classic. [Waveshare board overview](https://docs.waveshare.com/ESP32-S3-Touch-LCD-3.5B)
- The backlight uses the GPIO 6 PWM circuit from Waveshare's example. The
  slider adjusts duty cycle. Touch accuracy results depend on where the
  tester taps. [Pinned Waveshare display and touchscreen example](https://github.com/waveshareteam/ESP32-S3-Touch-LCD-3.5B/tree/3698bcafe6f6b331e45cd8a0d9d350ccc4e4f749/examples/esp-idf/07_lvgl_image_sd/components/esp_bsp)
- The SD slot is wired for one-bit SDMMC in the vendor example. The application
  detects a card through the host and mount result. A missing or unresponsive
  card can produce the same timeout. Unsupported or damaged filesystems may fail
  to mount. Writes require explicit user action and formatting is disabled.
  Interrupted tests can leave a `DIAGnn.TMP` file. Each run exclusively creates
  its own file and cleans up that file only. [Board schematics and examples](https://docs.waveshare.com/ESP32-S3-Touch-LCD-3.5B/Resources-And-Documents)
- The AXP2101 at I²C address 0x34 supplies battery presence, current direction,
  VBUS power-good and fuel gauge readings. Battery detection depends on the
  PMU configuration and supply. The application reads the PMU without changing
  charging or power configuration. [AXP2101 datasheet](https://files.waveshare.com/wiki/common/X-power-AXP2101_SWcharge_V1.0.pdf)
- The PCF85063A at I²C address 0x51 exposes an oscillator-stop flag. RTC retention
  depends on a continuing supply from the documented main or RTC battery
  circuit. The application compares the boot reading with a UTC checkpoint in
  flash. Verify the power conditions and elapsed time externally to establish
  cold-power retention. [Waveshare board overview](https://docs.waveshare.com/ESP32-S3-Touch-LCD-3.5B), [PCF85063A datasheet](https://www.nxp.com/docs/en/data-sheet/PCF85063A.pdf)

## Removable media lifecycle (#4)

- Both Type B schematic revisions show the card-detect switch unconnected.
  The pinned example uses one-bit SDMMC on GPIO 9, 10 and 11 with no CD or WP GPIO.
- Host tests passed for attachment changes, the health deadline, existing
  artifact handling, session invalidation and worker cancellation.
- A clean ESP-IDF build and the regular workspace build passed. The flashed
  image was 590,032 bytes, with 86% of the factory partition free.
- The board booted the build stamped `2026-12-21 04:11:54 UTC`. The serial log
  confirmed a responsive FAT32 attachment.
- Physical extraction timing is measured from the most recent successful
  status check to invalidation, since the socket provides no extraction
  timestamp. The poll interval is 250 ms while attached and 1000 ms when
  absent. The health deadline is 1000 ms. Actual observation can also
  depend on task scheduling and SD response latency.
- Existing vault files are recognized by their names only. Header validation,
  authentication and transactional writes remain separate tickets. The
  card is inspected without modification until the diagnostic write test
  is explicitly requested.
- Physical extraction during real camera/KDF activity remains pending.
  Camera and key derivation are still represented by simulated workers
  in host tests.

### Diagnostic write-test follow-up

The tester reported a black-screen blink and missing test results on the
first removable-media build. Compiler stack-usage reports showed 5232 bytes
for `test_write`, 368 bytes for its worker caller and up to 672 bytes for
the directly called FatFs functions, exceeding the 6144-byte worker stack
even before deeper driver calls. The storage worker now uses 12288 bytes;
camera and KDF stack sizes remain unchanged. Host tests and compilation
passed. The original crash was not captured.

The corrected 12 KiB storage worker build was flashed and all three writes
verified. The build stamp was `2026-12-21 04:25:16 UTC`. Boot and initial
FAT32 detection succeeded. Serial output confirmed successful write, read and
cleanup before and after card reinsertion. On removal, the session was
invalidated 260 ms after the last successful status check; the physical
extraction instant is unavailable. The card reattached successfully and
the tester confirmed the diagnostic worked. No unexpected reset was seen
in the captured sequence.

## TOTP and account provisioning (#8)

- `./tools/test-totp.sh` passed all 18 RFC 6238 and ten RFC 4226 vectors,
  canonical Base32, URI validation, manual input, leading zeros, post-2038
  timestamps, countdown and session access checks using bundled Mbed TLS.
- `./tools/test-session.sh` passed all four existing suites.
- `./tools/idf.sh build` passed with the TOTP component compiled. The
  diagnostic UI does not expose secret entry or codes; authenticated vault
  integration and target-side execution of production TOTP remain pending.

### TOTP on-device diagnostic

The build stamped `2026-12-21 04:40:58 UTC` was flashed with all three
writes verified. The ESP32 boot log reported `TOTP self-test PASS:
RFC6238=18/18 RFC4226=10/10 parser=9/9` and successfully attached the FAT32
card. This verifies execution with target Mbed TLS. Visual comparison of the
live public-fixture code and countdown remains a manual test.

## Cryptographic providers (#9)

- Host crypto tests passed fixed device and recovery derivation vectors,
  AES-GCM known-answer and round-trip checks, tampered key, nonce, AAD,
  ciphertext and tag rejection, provider failures and fresh nonce requests.
- TOTP and lifecycle/worker suites passed. The target diagnostic build linked
  successfully with HKDF enabled, secure boot and flash encryption disabled.
- The diagnostic exposes a public-fixture self-test and a provisional
  100,000-iteration PIN benchmark. Production key provisioning, eFuse HMAC
  testing with a protected root, vault serialization and retry policy
  remain separate work.

The #9 diagnostic build stamped `2026-12-21 20:17:14 UTC` was flashed.
All three writes verified, and startup passed the TOTP self-test and mounted
the FAT32 card. No unexpected reset appeared in the boot capture. The
crypto self-test button still requires tester interaction.

## Production profile (#15)

- ESP-IDF v5.5.7 built the regular and opt-in production profiles and
  passed the partition size checks. The production configuration uses
  Release flash encryption, secure ROM download mode, encrypted NVS and
  the protected HMAC provider. Secure Boot is disabled.
- The production bootloader was 29,168 bytes, with 3,600 bytes available
  before the partition table. The factory application partition retained
  approximately 80% free space.
- The Waveshare board was identified in ROM download mode on Windows COM6.
  Read-only inspection found an unused key block. A unique HMAC root was
  provisioned in `BLOCK_KEY0` and readback confirmed the `HMAC_UP` purpose
  and both read and write protection. No key material was logged.
- At that check, flash encryption and Secure Boot were off. The encrypted
  update path and end-to-end checks on the encrypted device still require
  hardware validation. See [SECURITY.md](SECURITY.md).
