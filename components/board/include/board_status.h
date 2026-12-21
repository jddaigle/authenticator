#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include "esp_err.h"

typedef struct {
    int x;
    int y;
    bool sampled;
    bool pressed;
} board_touch_t;

typedef enum {
    BOARD_RTC_UNAVAILABLE,
    BOARD_RTC_STOPPED,
    BOARD_RTC_INVALID,
    BOARD_RTC_RUNNING,
} board_rtc_state_t;

typedef struct {
    bool vbus_good;
    bool battery_detect_enabled;
    bool battery_present;
    unsigned current_direction;
    int percent;
} board_battery_t;

board_touch_t board_touch_status(void);
esp_err_t board_set_brightness(unsigned percent);
board_rtc_state_t board_rtc_read(time_t *utc);
esp_err_t board_rtc_set(time_t utc);
esp_err_t board_battery_read(board_battery_t *battery);
