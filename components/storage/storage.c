#include "nvs_flash.h"
#include "storage.h"

static esp_err_t open_checkpoint(nvs_open_mode_t mode, nvs_handle_t *handle)
{
    esp_err_t err = nvs_flash_init();
    return err == ESP_OK ? nvs_open("hw_diag", mode, handle) : err;
}

esp_err_t storage_rtc_checkpoint_read(time_t *utc)
{
    nvs_handle_t handle;
    esp_err_t err = open_checkpoint(NVS_READONLY, &handle);
    if (err == ESP_OK) {
        int64_t timestamp;
        err = nvs_get_i64(handle, "rtc_utc", &timestamp);
        nvs_close(handle);
        if (err == ESP_OK) {
            *utc = timestamp;
        }
    }
    return err;
}

esp_err_t storage_rtc_checkpoint_save(time_t utc)
{
    nvs_handle_t handle;
    esp_err_t err = open_checkpoint(NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        err = nvs_set_i64(handle, "rtc_utc", utc);
        if (err == ESP_OK) {
            err = nvs_commit(handle);
        }
        nvs_close(handle);
    }
    return err;
}
