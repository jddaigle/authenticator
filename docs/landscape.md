# Fixed landscape interface (#5)

The firmware uses one logical orientation, 480 × 320 landscape, for the
authenticator and hardware diagnostics. The existing landscape design
references guide the layouts for implemented screens. Portrait selection
and automatic orientation tracking are outside this scope.

## Panel and touch

The Waveshare Type B has a native 320 × 480 AXS15231B panel. Its pinned
QSPI driver sends the first native row strip with RAMWR and subsequent
strips with RAMWRC. The firmware retains the verified native panel
addressing and rotates the logical LVGL framebuffer when copying each
48-row strip into the existing internal DMA buffer. This requires no
additional full framebuffer and preserves the RGB565 byte order.

The touch mapping follows rotation 1 in Waveshare's pinned
[`bsp_touch.c`](https://github.com/waveshareteam/ESP32-S3-Touch-LCD-3.5B/blob/3698bcafe6f6b331e45cd8a0d9d350ccc4e4f749/examples/esp-idf/07_lvgl_image_sd/components/esp_bsp/bsp_touch.c).

```
logical x = native touch y
logical y = 319 - native touch x
```

The native panel's top-right pixel becomes the logical top-left pixel.
All panel power, pin assignments and bus configuration follow the existing
[hardware documentation](../README.md#board-wiring-and-memory).
The touch driver requires two consecutive missing reports before releasing
a held contact, preventing a single interrupted report from generating
an additional tap. A new contact after a confirmed release is accepted
immediately, including repeated PIN digits.

## Landscape layouts

The full-height PIN keypad sits beside the masked input and primary action,
with four evenly spaced rows, a double-width zero and a backspace icon. The
recovery QR sits beside the grouped key and confirmation. The account list
uses two columns with live countdowns below the centered vault title. The
Settings, Lock, Edit and Scan QR toolbar follows the accounts in the scrollable list. Account entry fields
share horizontal rows; the masked Base32 keypad and the text keyboard use
the wider screen. The camera uses a fullscreen viewfinder with an overlaid shutter and scan controls.
The diagnostic UTC editor shares the PIN keypad layout. Other existing status and confirmation screens retain scrollable
content. Authentication, cancellation and verified storage behavior are
independent of display orientation.

The existing Montserrat fonts and dark palette are used consistently, with
a shared secondary button style, chartreuse primary actions and explicit
pressed/disabled feedback. Destructive account confirmation has a distinct
danger color. The default LVGL theme uses dark controls for keyboards,
dropdowns and diagnostics.

## Verification

Run `./tools/test-display.sh`. It checks the actual native-strip conversion
and inverse touch transform at all 153,600 pixel positions, including
the four corners and invalid native coordinates, as well as transient
missed touch reports and deliberate repeated taps. The other host test
suites exercise the unchanged application flows.

After flashing, hold the board in the orientation where the former
portrait top edge is on the left. On **Settings → Screen**, step
through the full-screen colors and tap all five landscape touch targets.
Check these additional physical interactions:

- Insert/remove card, create or unlock a test collection, enter a masked
  PIN, and check that recovery acknowledgement is visible and actionable.
- Tap each PIN key once, enter consecutive identical digits, and confirm
  that backspace erases one digit per tap.
- Add/edit/delete several synthetic accounts, scroll the two-column list
  and check long issuer/account names, 6/8-digit codes and countdowns.
- Use the text and Base32 keyboards, algorithm/digits selection, review
  and confirmation. Confirm cancel and lock clear sensitive fields.
- Scan a public QR with the fullscreen preview. Cancel and retry, or
  use manual entry.
- Open the diagnostic UTC editor and verify that all 14 digits, Save and
  Cancel remain accessible. Check diagnostic tabs and their scrolling.

Test report: all 153,600 pixel/touch mappings, touch debounce and session
tests passed. Both ESP-IDF firmware builds succeeded with 82% of the
application partition free. The landscape test-root firmware was flashed
successfully. Physical testing prompted the larger PIN keypad and touch
debounce changes. The updated firmware was flashed successfully; the
remaining physical checks above are pending. Deferred account-recovery
and device-provisioning screens are tracked by their existing tickets.
