# Hardware validation results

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

Follow the on-device procedure in [README.md](README.md) and record
observed results for the remaining physical checks.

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
