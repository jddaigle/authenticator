#include "keyboard.h"
#include "tinyusb.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static bool mounted, suspended, endpoint_ready;
static int64_t time_us;
static unsigned installs, reports;
static uint8_t keys[64];
static void (*usb_event)(tinyusb_event_t *, void *);

esp_err_t tinyusb_driver_install(const tinyusb_config_t *config)
{
    installs++;
    usb_event = config->event_cb;
    return ESP_OK;
}
bool tud_mounted(void) { return mounted; }
bool tud_suspended(void) { return suspended; }
bool tud_hid_ready(void) { return endpoint_ready; }
int64_t esp_timer_get_time(void) { return time_us; }
void vault_crypto_clear(void *data, size_t length) { memset(data, 0, length); }

bool tud_hid_keyboard_report(uint8_t id, uint8_t modifier, const uint8_t keycode[6])
{
    assert(id == 0 && modifier == 0 && mounted && !suspended && endpoint_ready);
    assert(reports < sizeof(keys));
    keys[reports++] = keycode ? keycode[0] : 0;
    endpoint_ready = false;
    return true;
}

static void step(bool allowed)
{
    endpoint_ready = true;
    time_us += 10000;
    keyboard_update(allowed);
}

int main(void)
{
    assert(keyboard_start() && keyboard_start() && installs == 1);
    assert(!keyboard_type_code("123456", 1000));
    mounted = true;
    step(true);
    assert(reports == 0);
    assert(!keyboard_type_code("12345", 1000));
    assert(!keyboard_type_code("12345x", 1000));
    assert(keyboard_type_code("100001", 1000));
    assert(!keyboard_type_code("123456", 1000));
    for (unsigned i = 0; i < 13; i++) step(true);
    const uint8_t expected[] = {HID_KEY_1, 0, HID_KEY_0, 0, HID_KEY_0, 0,
                                HID_KEY_0, 0, HID_KEY_0, 0, HID_KEY_1, 0};
    assert(reports == sizeof(expected) && !memcmp(keys, expected, sizeof(expected)) && !keyboard_busy());

    assert(keyboard_type_code("12345678", 2000));
    step(true);
    assert(reports == 13);
    step(false); // Authentication/clock/navigation revoked: release, then stop.
    step(true);
    assert(reports == 14 && keys[13] == 0 && !keyboard_busy());

    assert(keyboard_type_code("123456", time_us / 1000 + 15));
    step(true);
    step(true); // Code expires between press and release.
    step(true);
    assert(reports == 16 && keys[15] == 0 && !keyboard_busy());

    assert(keyboard_type_code("123456", 3000));
    tinyusb_event_t event = {.id = TINYUSB_EVENT_DETACHED};
    usb_event(&event, NULL); // Reconnected before the next main-task poll.
    step(true);
    assert(reports == 16 && !keyboard_busy());
    assert(keyboard_type_code("123456", 3000));
    step(true);
    suspended = true;
    step(true);
    suspended = false;
    step(true); // Release the key on resume, without resending the code.
    step(true);
    assert(reports == 18 && keys[17] == 0 && !keyboard_busy());
    puts("PASS: USB HID digit press/release, repeated digits, cancellation, expiry, reconnect and suspend");
}
