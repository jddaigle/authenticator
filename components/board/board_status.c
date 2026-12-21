#include "board_internal.h"
#include "board_status.h"
#include "driver/i2c_master.h"
#include "esp_check.h"

enum {
    RTC_ADDRESS = 0x51,
    RTC_CONTROL_1 = 0x00,
    RTC_SECONDS = 0x04,
    RTC_OS = 0x80,
    RTC_STOP = 0x20,
    PMU_ADDRESS = 0x34,
    PMU_STATUS = 0x00,
    PMU_BAT_DETECT = 0x68,
    PMU_BAT_PERCENT = 0xa4,
};
static const char *TAG = "board_status";
static i2c_master_dev_handle_t rtc;
static i2c_master_dev_handle_t pmu;

static void add_device(i2c_master_bus_handle_t bus, uint8_t address, i2c_master_dev_handle_t *out)
{
    const i2c_device_config_t config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = address,
        .scl_speed_hz = 400000,
    };
    esp_err_t err = i2c_master_bus_add_device(bus, &config, out);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "I2C device 0x%02x setup: %s", address, esp_err_to_name(err));
    }
}

void board_status_init(i2c_master_bus_handle_t bus)
{
    add_device(bus, RTC_ADDRESS, &rtc);
    add_device(bus, PMU_ADDRESS, &pmu);
}

static esp_err_t read_registers(i2c_master_dev_handle_t device, uint8_t reg, uint8_t *out, size_t length)
{
    return device ? i2c_master_transmit_receive(device, &reg, 1, out, length, 50)
                  : ESP_ERR_INVALID_STATE;
}

static int decode_bcd(uint8_t value)
{
    int tens = value >> 4;
    int ones = value & 0x0f;
    return tens <= 9 && ones <= 9 ? tens * 10 + ones : -1;
}

static uint8_t encode_bcd(int value)
{
    return ((value / 10) << 4) | (value % 10);
}

board_rtc_state_t board_rtc_read(time_t *utc)
{
    uint8_t control;
    uint8_t data[7];
    if (read_registers(rtc, RTC_CONTROL_1, &control, 1) != ESP_OK ||
        read_registers(rtc, RTC_SECONDS, data, sizeof(data)) != ESP_OK) {
        return BOARD_RTC_UNAVAILABLE;
    }
    if ((data[0] & RTC_OS) || (control & RTC_STOP)) {
        return BOARD_RTC_STOPPED;
    }
    struct tm calendar = {
        .tm_sec = decode_bcd(data[0] & 0x7f),
        .tm_min = decode_bcd(data[1] & 0x7f),
        .tm_hour = decode_bcd(data[2] & 0x3f),
        .tm_mday = decode_bcd(data[3] & 0x3f),
        .tm_mon = decode_bcd(data[5] & 0x1f) - 1,
        .tm_year = 100 + decode_bcd(data[6]),
    };
    struct tm normalized = calendar;
    time_t timestamp = mktime(&normalized);
    if (timestamp == (time_t)-1 || calendar.tm_year < 100 ||
        normalized.tm_year != calendar.tm_year || normalized.tm_mon != calendar.tm_mon ||
        normalized.tm_mday != calendar.tm_mday || normalized.tm_hour != calendar.tm_hour ||
        normalized.tm_min != calendar.tm_min || normalized.tm_sec != calendar.tm_sec) {
        return BOARD_RTC_INVALID;
    }
    *utc = timestamp;
    return BOARD_RTC_RUNNING;
}

esp_err_t board_rtc_set(time_t utc)
{
    struct tm calendar;
    if (!gmtime_r(&utc, &calendar) || calendar.tm_year < 100 || calendar.tm_year > 199) {
        return ESP_ERR_INVALID_ARG;
    }
    uint8_t control;
    ESP_RETURN_ON_ERROR(read_registers(rtc, RTC_CONTROL_1, &control, 1), TAG, "Read RTC control");
    // One transaction keeps the calendar coherent. Clear OS in the seconds byte.
    const uint8_t data[] = {
        RTC_SECONDS, encode_bcd(calendar.tm_sec), encode_bcd(calendar.tm_min),
        encode_bcd(calendar.tm_hour), encode_bcd(calendar.tm_mday), calendar.tm_wday,
        encode_bcd(calendar.tm_mon + 1), encode_bcd(calendar.tm_year - 100),
    };
    ESP_RETURN_ON_ERROR(i2c_master_transmit(rtc, data, sizeof(data), 50), TAG, "Set RTC calendar");
    if (control & RTC_STOP) {
        const uint8_t resume[] = {RTC_CONTROL_1, control & ~RTC_STOP};
        return i2c_master_transmit(rtc, resume, sizeof(resume), 50);
    }
    return ESP_OK;
}

esp_err_t board_battery_read(board_battery_t *battery)
{
    uint8_t status[2];
    uint8_t detect;
    esp_err_t err = read_registers(pmu, PMU_STATUS, status, sizeof(status));
    if (err == ESP_OK) {
        err = read_registers(pmu, PMU_BAT_DETECT, &detect, 1);
    }
    if (err != ESP_OK) {
        return err;
    }
    *battery = (board_battery_t){
        .vbus_good = status[0] & (1 << 5),
        .battery_detect_enabled = detect & 1,
        .battery_present = status[0] & (1 << 3),
        .current_direction = (status[1] >> 5) & 3,
        .percent = -1,
    };
    uint8_t percent;
    if (battery->battery_detect_enabled && battery->battery_present &&
        read_registers(pmu, PMU_BAT_PERCENT, &percent, 1) == ESP_OK && percent <= 100) {
        battery->percent = percent;
    }
    return ESP_OK;
}
