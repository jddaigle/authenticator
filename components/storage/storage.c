#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "app_workers.h"
#include "board.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "nvs_flash.h"
#include "sdmmc_cmd.h"
#include "storage.h"

static const char *TAG = "sd_check";
static const char *mount_path = "/sdcard";
static bool diagnostic_pending;

_Static_assert(sizeof(storage_sd_result_t) <= APP_WORK_BYTES, "SD result must fit the worker mailbox");

static bool may_write(const app_work_job_t *job, sdmmc_card_t *card)
{
    return app_workers_job_is_current(job) && sdmmc_get_status(card) == ESP_OK &&
           app_workers_job_is_current(job);
}

static void test_file(const app_work_job_t *job, sdmmc_card_t *card, storage_sd_result_t *result)
{
    // Exclusive 8.3 names work even with long filename support disabled.
    char path[32];
    int file = -1;
    for (unsigned i = 0; i < 100; i++) {
        if (!may_write(job, card)) {
            result->write = ESP_ERR_INVALID_STATE;
            return;
        }
        snprintf(path, sizeof(path), "%s/DIAG%02u.TMP", mount_path, i);
        file = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
        if (file >= 0 || errno != EEXIST) {
            break;
        }
    }
    if (file < 0) {
        ESP_LOGW(TAG, "Create diagnostic file failed (errno %d)", errno);
        result->write = ESP_FAIL;
        return;
    }

    uint8_t pattern[512];
    uint8_t observed[sizeof(pattern)];
    for (size_t i = 0; i < sizeof(pattern); i++) {
        pattern[i] = (uint8_t)(i ^ (i >> 8) ^ 0x5a);
    }
    bool written = may_write(job, card) &&
                   write(file, pattern, sizeof(pattern)) == sizeof(pattern) &&
                   may_write(job, card) && fsync(file) == 0;
    if (close(file) != 0) {
        written = false;
    }
    result->write = written ? ESP_OK : ESP_FAIL;

    if (written && app_workers_job_is_current(job)) {
        result->read = ESP_FAIL;
        file = open(path, O_RDONLY);
        if (file >= 0) {
            uint8_t extra;
            bool matched = read(file, observed, sizeof(observed)) == sizeof(observed) &&
                           memcmp(pattern, observed, sizeof(pattern)) == 0 &&
                           read(file, &extra, 1) == 0;
            if (close(file) == 0 && matched) {
                result->read = ESP_OK;
            }
        }
    }

    if (!may_write(job, card)) {
        result->cleanup = ESP_ERR_INVALID_STATE;
    } else if (unlink(path) != 0) {
        ESP_LOGW(TAG, "Remove diagnostic file failed (errno %d)", errno);
        result->cleanup = ESP_FAIL;
    }
}

static void check_card(const app_work_job_t *job, app_work_result_t *work_result)
{
    storage_sd_result_t result = {
        .space = ESP_ERR_NOT_FINISHED,
        .write = ESP_ERR_NOT_FINISHED,
        .read = ESP_ERR_NOT_FINISHED,
        .cleanup = ESP_ERR_NOT_FINISHED,
    };
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    sdmmc_slot_config_t slot = board_sd_slot();
    const esp_vfs_fat_mount_config_t options = {
        .format_if_mount_failed = false,
        .max_files = 1,
    };
    sdmmc_card_t *card;
    result.mount = esp_vfs_fat_sdmmc_mount(mount_path, &host, &slot, &options, &card);
    if (result.mount == ESP_OK) {
        result.space = esp_vfs_fat_info(mount_path, &result.total_bytes, &result.free_bytes);
        result.cleanup = ESP_OK;
        if (job->kind == APP_WORK_STORAGE_DIAGNOSTIC_WRITE) {
            test_file(job, card, &result);
        }
        esp_err_t err = esp_vfs_fat_sdcard_unmount(mount_path, card);
        if (err != ESP_OK) {
            result.cleanup = err;
        }
    }
    ESP_LOGI(TAG, "Mount=%s space=%s write=%s read=%s cleanup=%s",
             esp_err_to_name(result.mount), esp_err_to_name(result.space),
             esp_err_to_name(result.write), esp_err_to_name(result.read),
             esp_err_to_name(result.cleanup));
    memcpy(work_result->bytes, &result, sizeof(result));
    work_result->size = sizeof(result);
}

esp_err_t storage_sd_start(bool write_test)
{
    app_work_kind_t kind = write_test ? APP_WORK_STORAGE_DIAGNOSTIC_WRITE :
                                      APP_WORK_STORAGE_DIAGNOSTIC_READ;
    if (diagnostic_pending || !app_workers_submit(kind, check_card, NULL, 0)) {
        return ESP_ERR_INVALID_STATE;
    }
    diagnostic_pending = true;
    return ESP_OK;
}

bool storage_sd_poll(storage_sd_result_t *result)
{
    if (!diagnostic_pending) {
        return false;
    }
    app_work_result_t work;
    if (app_workers_poll(APP_WORK_STORAGE_DIAGNOSTIC_READ, &work)) {
        if (work.size == sizeof(*result)) {
            memcpy(result, work.bytes, sizeof(*result));
        } else {
            *result = (storage_sd_result_t){.mount = ESP_FAIL};
        }
        app_workers_clear(&work, sizeof(work));
    } else if (app_workers_pending(APP_WORK_STORAGE_DIAGNOSTIC_READ)) {
        return false;
    } else {
        *result = (storage_sd_result_t){.mount = ESP_ERR_INVALID_STATE};
    }
    diagnostic_pending = false;
    return true;
}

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
