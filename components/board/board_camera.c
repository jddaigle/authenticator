#include "board_camera.h"
#include "board_internal.h"
#include "esp_camera.h"
#include "sensor.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "vault_crypto.h"

static bool active;
static camera_fb_t *held;
static size_t expected_length;

static void clear_held_frame(void)
{
    if (held) {
        size_t length = held->len < expected_length ? held->len : expected_length;
        vault_crypto_clear(held->buf, length);
    }
}

esp_err_t board_camera_start(board_camera_resolution_t resolution)
{
    if (active || (resolution != BOARD_CAMERA_VGA && resolution != BOARD_CAMERA_QVGA))
        return ESP_ERR_INVALID_STATE;
    esp_err_t result = board_camera_power(true);
    if (result != ESP_OK) {
        board_camera_power(false);
        return result;
    }
    vTaskDelay(pdMS_TO_TICKS(20));

    // Verified against Waveshare 01_factory bsp_camera.c and both Type B
    // schematics. PWDN is on the expander; sensor RESET is wired via RC.
    // SCCB reuses I2C0 without owning the touch/RTC/PMU bus.
    const camera_config_t config = {
        .pin_pwdn = -1, .pin_reset = -1,
        .pin_xclk = 38, .pin_pclk = 41, .pin_vsync = 17, .pin_href = 18,
        .pin_d0 = 45, .pin_d1 = 47, .pin_d2 = 48, .pin_d3 = 46,
        .pin_d4 = 42, .pin_d5 = 40, .pin_d6 = 39, .pin_d7 = 21,
        .pin_sccb_sda = -1, .pin_sccb_scl = -1, .sccb_i2c_port = I2C_NUM_0,
        .xclk_freq_hz = 20000000,
        // S3 uses LCD_CAM for XCLK. Reserve unused LEDC settings as well;
        // the display backlight owns timer 0/channel 0.
        .ledc_timer = LEDC_TIMER_1, .ledc_channel = LEDC_CHANNEL_1,
        .pixel_format = PIXFORMAT_GRAYSCALE,
        .frame_size = resolution == BOARD_CAMERA_VGA ? FRAMESIZE_VGA : FRAMESIZE_QVGA,
        .jpeg_quality = 12, .fb_count = 1,
        .fb_location = CAMERA_FB_IN_PSRAM, .grab_mode = CAMERA_GRAB_WHEN_EMPTY,
    };
    expected_length = resolution == BOARD_CAMERA_VGA ? 640 * 480 : 320 * 240;
    result = esp_camera_init(&config);
    if (result == ESP_OK) {
        active = true;
        sensor_t *sensor = esp_camera_sensor_get();
        if (!sensor || sensor->id.PID != OV5640_PID) result = ESP_ERR_NOT_SUPPORTED;
        else if (sensor->set_vflip(sensor, 1) != 0) result = ESP_FAIL;
    }
    if (result != ESP_OK) board_camera_stop();
    return result;
}

esp_err_t board_camera_capture(board_camera_frame_t *frame)
{
    if (!active || !frame) return ESP_ERR_INVALID_STATE;
    *frame = (board_camera_frame_t){0};
    if (held) {
        clear_held_frame();
        esp_camera_fb_return(held);
    }
    held = esp_camera_fb_get();
    if (!held) return ESP_ERR_TIMEOUT;
    if (held->format != PIXFORMAT_GRAYSCALE ||
        !((held->width == 640 && held->height == 480) || (held->width == 320 && held->height == 240)) ||
        held->len != held->width * held->height) return ESP_ERR_INVALID_SIZE;
    *frame = (board_camera_frame_t){held->buf, held->len, held->width, held->height};
    return ESP_OK;
}

esp_err_t board_camera_set_image_controls(int brightness, int contrast, int exposure)
{
    if (brightness < -3 || brightness > 3 || contrast < -3 || contrast > 3 ||
        exposure < -5 || exposure > 5) return ESP_ERR_INVALID_ARG;
    sensor_t *sensor = active ? esp_camera_sensor_get() : NULL;
    if (!sensor) return ESP_ERR_INVALID_STATE;
    bool ok = true;
    if (sensor->status.brightness != brightness && sensor->set_brightness(sensor, brightness) != 0) ok = false;
    if (sensor->status.contrast != contrast && sensor->set_contrast(sensor, contrast) != 0) ok = false;
    if (sensor->status.ae_level != exposure && sensor->set_ae_level(sensor, exposure) != 0) ok = false;
    return ok ? ESP_OK : ESP_FAIL;
}

esp_err_t board_camera_stop(void)
{
    esp_err_t result = ESP_OK;
    if (active) {
        // With fb_count=1, retaining the last borrowed buffer prevents another
        // capture into it. The pinned driver's deinit stops DMA and frees
        // every framebuffer even if it is held by the sole consumer.
        clear_held_frame();
        result = esp_camera_deinit();
        held = NULL;
        active = false;
    }
    esp_err_t power = board_camera_power(false);
    return result == ESP_OK ? power : result;
}
