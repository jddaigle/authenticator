#include "keyboard.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "class/hid/hid_device.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "vault_crypto.h"
#include <stdatomic.h>
#include <string.h>

// A single boot-compatible keyboard interface. No mouse or storage interfaces.
static const uint8_t report_descriptor[] = { TUD_HID_REPORT_DESC_KEYBOARD() };
static const uint8_t config_descriptor[] = {
    TUD_CONFIG_DESCRIPTOR(1, 1, 0, TUD_CONFIG_DESC_LEN + TUD_HID_DESC_LEN, 0, 500),
    TUD_HID_DESCRIPTOR(0, 4, HID_ITF_PROTOCOL_KEYBOARD, sizeof(report_descriptor), 0x81, 8, 10),
};
static const char *string_descriptor[] = {
    (const char[]){0x09, 0x04}, "Authenticator", "TOTP Keyboard", "", "Keyboard",
};
static bool started;
static bool key_down;
static char pending[9];
static unsigned position;
static uint64_t deadline;
static atomic_uint disconnect_generation;
static unsigned seen_generation;

static void usb_event(tinyusb_event_t *event, void *arg)
{
    (void)arg;
    if (event->id == TINYUSB_EVENT_DETACHED)
        atomic_fetch_add_explicit(&disconnect_generation, 1, memory_order_relaxed);
}

uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance)
{
    (void)instance;
    return report_descriptor;
}

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type,
                              uint8_t *buffer, uint16_t reqlen)
{
    (void)instance; (void)report_id; (void)report_type; (void)buffer; (void)reqlen;
    return 0;
}

void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type,
                           uint8_t const *buffer, uint16_t bufsize)
{
    (void)instance; (void)report_id; (void)report_type; (void)buffer; (void)bufsize;
}

bool keyboard_start(void)
{
    if (started) return true;
    tinyusb_config_t config = TINYUSB_DEFAULT_CONFIG(usb_event);
    config.descriptor.full_speed_config = config_descriptor;
    config.descriptor.string = string_descriptor;
    config.descriptor.string_count = sizeof(string_descriptor) / sizeof(string_descriptor[0]);
    esp_err_t result = tinyusb_driver_install(&config);
    if (result != ESP_OK) {
        ESP_LOGW("keyboard", "USB keyboard initialization: %s", esp_err_to_name(result));
        return false;
    }
    started = true;
    return true;
}

bool keyboard_connected(void)
{
    return started && tud_mounted() && !tud_suspended();
}

bool keyboard_busy(void)
{
    return pending[0] != 0 || key_down;
}

static uint64_t now_ms(void)
{
    return (uint64_t)esp_timer_get_time() / 1000;
}

bool keyboard_type_code(const char *code, uint64_t deadline_ms)
{
    if (!code || !keyboard_connected() || keyboard_busy() || deadline_ms <= now_ms() ||
        seen_generation != atomic_load_explicit(&disconnect_generation, memory_order_relaxed)) return false;
    size_t length = strlen(code);
    if (length != 6 && length != 8) return false;
    for (size_t i = 0; i < length; i++) {
        if (code[i] < '0' || code[i] > '9') return false;
    }
    memcpy(pending, code, length + 1);
    position = 0;
    deadline = deadline_ms;
    return true;
}

void keyboard_cancel(void)
{
    vault_crypto_clear(pending, sizeof(pending));
    position = 0;
    deadline = 0;
}

void keyboard_update(bool allowed)
{
    if (!started) return;
    unsigned generation = atomic_load_explicit(&disconnect_generation, memory_order_relaxed);
    if (seen_generation != generation) {
        seen_generation = generation;
        keyboard_cancel();
        key_down = false;
    }
    if (!keyboard_connected()) {
        keyboard_cancel();
        if (!tud_mounted()) key_down = false;
        return;
    }
    if (!allowed || now_ms() >= deadline) keyboard_cancel();
    if (!tud_hid_ready()) return;
    // Release every key, even when a request is cancelled midway.
    if (key_down) {
        if (tud_hid_keyboard_report(0, 0, NULL)) key_down = false;
        return;
    }
    if (!pending[position]) {
        keyboard_cancel();
        return;
    }
    const char digit = pending[position];
    uint8_t keycode[6] = {digit == '0' ? HID_KEY_0 : HID_KEY_1 + digit - '1'};
    if (tud_hid_keyboard_report(0, 0, keycode)) {
        position++;
        key_down = true;
    }
    vault_crypto_clear(keycode, sizeof(keycode));
}
