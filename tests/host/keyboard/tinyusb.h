#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef int esp_err_t;
#define ESP_OK 0
#define TUD_CONFIG_DESC_LEN 9
#define TUD_HID_DESC_LEN 25
#define TUD_HID_REPORT_DESC_KEYBOARD(...) 0
#define TUD_CONFIG_DESCRIPTOR(...) 0
#define TUD_HID_DESCRIPTOR(...) 0
#define HID_ITF_PROTOCOL_KEYBOARD 1
#define HID_KEY_1 0x1e
#define HID_KEY_0 0x27
typedef enum { TINYUSB_EVENT_ATTACHED, TINYUSB_EVENT_DETACHED } tinyusb_event_id_t;
typedef struct { tinyusb_event_id_t id; } tinyusb_event_t;
typedef int hid_report_type_t;
typedef struct {
    struct { const uint8_t *full_speed_config; const char **string; int string_count; } descriptor;
    void (*event_cb)(tinyusb_event_t *, void *);
} tinyusb_config_t;
esp_err_t tinyusb_driver_install(const tinyusb_config_t *config);
bool tud_mounted(void);
bool tud_suspended(void);
bool tud_hid_ready(void);
bool tud_hid_keyboard_report(uint8_t report_id, uint8_t modifier, const uint8_t keycode[6]);
