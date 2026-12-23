# OV5640 camera and TOTP QR scanning (#7)

The firmware supports scanning a TOTP setup QR from the OV5640 fitted to
the Waveshare ESP32-S3-Touch-LCD-3.5B-C kit. The bare Type B provides the
same camera connector. The camera is optional, and manual entry remains
available. The recovery screen uses the same shutter to scan a saved vault
recovery QR. OV2640 support remains deferred.

## Board verification

The pin mapping below was cross-checked against both Waveshare Type B
schematics and the official factory camera example at the same pinned
Waveshare revision used by the existing board support.

| Signal | ESP32-S3 / Type B connection |
| --- | --- |
| DVP D0–D7 (Y2–Y9) | 45, 47, 48, 46, 42, 40, 39, 21 |
| XCLK | GPIO 38, 20 MHz |
| PCLK | GPIO 41 |
| VSYNC | GPIO 17 |
| HREF | GPIO 18 |
| SCCB SDA / SCL | GPIO 8 / 7, existing I²C0 bus |
| PWDN | TCA9554 EXIO0, active high, schematic 10 kΩ pulldown |
| RESET | Connector pin 6, RC pull-up; no controllable MCU GPIO |
| Ribbon | 24-pin DVP camera connector, fitted OV5640 module |

References: [Waveshare board overview](https://docs.waveshare.com/ESP32-S3-Touch-LCD-3.5B),
[factory bsp_camera.c](https://github.com/waveshareteam/ESP32-S3-Touch-LCD-3.5B/blob/3698bcafe6f6b331e45cd8a0d9d350ccc4e4f749/examples/esp-idf/01_factory/components/esp_bsp/bsp_camera.c),
[PCB V1 schematic](https://github.com/waveshareteam/ESP32-S3-Touch-LCD-3.5B/blob/3698bcafe6f6b331e45cd8a0d9d350ccc4e4f749/hardware/schematic/ESP32-S3-Touch-LCD-3.5B-V1-Schematic.pdf),
[PCB V2 schematic](https://github.com/waveshareteam/ESP32-S3-Touch-LCD-3.5B/blob/3698bcafe6f6b331e45cd8a0d9d350ccc4e4f749/hardware/schematic/ESP32-S3-Touch-LCD-3.5B-V2-Schematic.pdf).
The schematic confirms the connector electrical pinout. The physical
ribbon orientation on the operator's unit has not been inspected. Use the
factory-fitted camera orientation and the vendor connector illustration
when attaching a module. Disconnect power before handling its ribbon.

The board initializes EXIO0 in power-down. On a scan, the camera worker
drives it low, waits 20 ms, and lets the camera library perform sensor
probe and software reset. On stop, the driver deinitializes DMA and XCLK,
then the board drives PWDN high. Only OV5640 support is enabled in
`sdkconfig.defaults` and sensor identity is checked at runtime.

The camera's SCCB driver uses the existing I²C0 master with
`pin_sccb_sda=-1`, `pin_sccb_scl=-1`. The camera does not create or destroy
the shared touchscreen, RTC, PMU and expander bus. The Type B camera uses
the ESP32-S3 LCD_CAM peripheral for XCLK. Timer 1/channel 1 are specified
for camera configuration, leaving the backlight's LEDC timer 0/channel 0
undisturbed. The panel keeps its existing SPI2 QSPI interface and the SD
card retains its single-bit SDMMC connection.

## Pinned dependencies

- [Espressif esp32-camera 2.2.0](https://components.espressif.com/components/espressif/esp32-camera/versions/2.2.0/readme?language=en),
  Apache-2.0. Its shared-I²C ownership handling and ESP32-S3 XCLK
  deinitialization fixes are relevant to this board.
- [Espressif quirc 1.2.0~1](https://components.espressif.com/components/espressif/quirc),
  ISC. The managed component provides the maintained quirc C decoder.
- The camera component's managed JPEG dependency resolves to
  `espressif/esp_jpeg` 1.3.2 in `dependencies.lock`. Capture uses raw
  grayscale frames.

No network service or image file storage is used.

## Scan flow

Unlock a collection and tap **Scan QR**. The camera worker starts a VGA
(640 × 480) grayscale scan at 20 MHz. It crops the middle 320 × 480 pixels
and rotates them 90° counterclockwise to fill the 480 × 320 landscape
screen at native pixel size. The preview is transferred under a mutex to
LVGL, which converts it to RGB565. The preview runs independently of QR
decoding, at up to eight frames per second. Center the QR and tap the
white round shutter to analyze the visible image with quirc. Capture is
disabled during analysis. If no valid account is found, the live view
resumes with a result message and allows another capture. The screen
displays the measured preview rate and latest decode duration.

Tap the gear at the bottom left of the viewfinder to adjust OV5640 sensor
brightness and contrast (−3 to +3) and automatic exposure compensation
(−5 to +5). These ranges come from the pinned camera driver's OV5640
implementation. The controls update the actual captured image on the
camera worker between frames, including the image used for QR decoding.
Use a lower exposure setting if white areas are clipped. Tap **Reset** to
return to the tuned defaults of brightness −3, contrast +1 and exposure −4.
Settings are retained in RAM between
scans and reset on reboot. Tap the gear again to hide the overlay.

A captured QR can proceed to account confirmation when a single valid
canonical TOTP account is decoded. False candidate grids within one physical QR are
allowed, while two distinct valid TOTP accounts in the image require the
user to isolate a single code. At most 16 candidate grids are examined per
frame. A mirrored QR may be retried via quirc's flip operation. Unreadable images retry a central crop and inverted contrast using the same bounded image buffer. The strict
TOTP URI parser accepts TOTP only. Unknown URLs, HOTP, migration payloads,
recovery-key payloads and malformed or oversized input never trigger
networking, setup or a write. A duplicate account is rejected before
confirmation.

The camera worker posts only the parsed account, via the existing bounded
ownership-transfer slot tied to the card/session epoch. Once the camera
is stopped, the application opens its existing account confirmation page
with the issuer, account, algorithm, digits and period. The secret stays
hidden. The explicit **Save account** button uses the verified encrypted
repository.

Tap **Manual entry** at any point to cancel the scan. The manual page also
offers **Scan QR (VGA)** and **Scan QR (QVGA)**. QVGA (320 × 240) displays
its full rotated 240 × 320 image centered on the screen at native pixel
size. It allows testing lower memory use and decode latency. Camera initialization or acquisition
failure returns to the manual page with an error. If a cancelled capture
is still unwinding, a new scan may briefly report the worker busy.

## Ownership and memory

The shared preview, UI grayscale copy and RGB565 canvas are allocated in
PSRAM during the scan and cleared on exit. The camera uses one PSRAM
framebuffer, and the worker wipes each successfully borrowed frame before
returning it to the driver. It retains and wipes the last frame until
deinit to avoid restarting capture into a just-cleared buffer. quirc's
image buffer, QR bitmap, decoded payload and temporary parsed accounts are
cleared before reuse/free. Third-party camera DMA buffers and decoder
internal scratch allocations remain owned by the respective libraries.
If capture fails before a framebuffer is returned, those driver-internal
allocations cannot be explicitly wiped through the public API.

The main task never accesses camera-driver frames or raw QR payloads.
Cancellation, manual fallback, lock, idle timeout and card removal
invalidate the scan epoch and clear the UI preview immediately. A pending
`esp_camera_fb_get` may take up to the pinned driver's four-second timeout
to finish before the worker deinitializes the camera. A stale decoded
result cannot reach confirmation or storage. The SD monitor continues
on its independent worker lane.

Nominal raw-frame sizes are 307,200 bytes (VGA) and 76,800 bytes (QVGA).
The worker's rotated image and quirc image are each 153,600 bytes in VGA
mode and 76,800 bytes in QVGA mode. The shared preview, UI grayscale copy
and RGB565 canvas total 614,400 bytes. The camera worker stack is 24 KiB to
accommodate quirc's decode/ECC scratch. During each hardware scan, serial
logs report frame count, capture count, elapsed time, average decode time, minimum sampled
free internal SRAM/PSRAM and worker stack reserve. No QR URI, secret,
account name or code is logged.

## Validation

Run `./tools/test-scanner.sh` after resolving managed dependencies. The
test uses the bundled Nayuki QR encoder to render synthetic grayscale QR
images and the pinned quirc decoder to decode them at both VGA and QVGA.
It checks pixel-exact counterclockwise rotation and cropping and decodes
QR codes from the rotated preview.
It covers valid and mirrored TOTP QR codes, no QR, unrelated URLs,
recovery QR, invalid secrets, multiple distinct accounts and cleared
decoder buffers. Session and worker tests cover the authenticated scan
transition, cancellation, manual fallback and stale results after removal.

For physical testing on a disposable test card with the explicit test-root
build:

1. Unlock, tap **Scan QR** and verify an upright fullscreen live preview
   and a white circular shutter on the right. If the OV5640
   module is absent, expect automatic manual fallback.
2. Display the [public test QR image](camera-test-qr.png) or the
   [explicit issuer fixture](camera-test-issuer-qr.png) on a separate screen.
   Verify that the live preview continues without analysis until the white
   shutter is tapped. Center the code, tap the shutter, verify the parsed fields and
   explicitly save.
3. Scan the same QR again and verify the **Account already exists** screen
   with **Scan again** and **Back to accounts**, without a write.
4. Capture an empty view, an unrelated QR, a recovery-key QR and two distinct
   account QR codes in view. Verify the result message, that preview resumes
   and another capture is available, and that ambiguous input is rejected.
5. From manual entry try QVGA. Compare preview fps and decode latency with
   VGA while varying distance and lighting. Check touchscreen, card
   detection and memory logs. Cancel or remove the card during a scan
   and verify that preview and account access disappear.
6. Open the gear overlay, vary brightness, contrast and exposure on the
   live preview, capture the same QR, and compare readability. Reset the
   controls and verify the tuned default values are restored.

Public fixture URI (for test cards only). The PNG was generated locally by
the bundled QR encoder using this payload:

```
otpauth://totp/Example:camera-demo?secret=JBSWY3DPEHPK3PXP
```

Eight additional public test fixtures exercise different explicit issuers
and account names (`test1@example.test` through `test8@example.test`):

- [GitHub Test](camera-test-qr-01.png)
- [Google Test](camera-test-qr-02.png)
- [Microsoft Test](camera-test-qr-03.png)
- [AWS Test](camera-test-qr-04.png)
- [Discord Test](camera-test-qr-05.png)
- [Dropbox Test](camera-test-qr-06.png)
- [Proton Test](camera-test-qr-07.png)
- [Example Bank](camera-test-qr-08.png)

All eight PNGs were decoded with the pinned quirc library and the issuer
and account fields matched the generated payloads.

A successful account scan leads to the confirmation page before changing
the encrypted vault.

## OV5640 validation results

Test report: the real-image QR decoder suite and all existing host regression
suites passed. Both protected-root and test-root ESP-IDF 5.5.7 firmware builds
passed, each with 82% of the application partition free. The serial log
confirmed the OV5640 sensor was detected. The operator reported a sharp
preview and successful QR scanning after the decoder retry improvements
were flashed.

The project owner subsequently confirmed that the camera checklist in
[#7](https://github.com/jddaigle/authenticator/issues/7) was tested and
worked on the device. This covers the VGA/QVGA preview and shutter, account
and recovery QR scanning, manual fallback, cancellation and card removal.
Exact frame rates, decode times, memory readings, distances and lighting
conditions were not supplied with the confirmation.
