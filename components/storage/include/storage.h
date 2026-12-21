#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include "esp_err.h"

typedef struct {
    esp_err_t mount;
    esp_err_t space;
    esp_err_t write;
    esp_err_t read;
    esp_err_t cleanup;
    uint64_t total_bytes;
    uint64_t free_bytes;
} storage_sd_result_t;

// Start and poll the diagnostic check from the main task after worker
// initialization. The storage worker owns the mount and file.
esp_err_t storage_sd_start(bool write_test);
bool storage_sd_poll(storage_sd_result_t *result);

esp_err_t storage_rtc_checkpoint_read(time_t *utc);
esp_err_t storage_rtc_checkpoint_save(time_t utc);
