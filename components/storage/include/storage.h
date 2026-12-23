#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include "esp_err.h"
#include "vault_repository.h"

typedef enum {
    STORAGE_SD_CHECKING,
    STORAGE_SD_NO_RESPONSE,
    STORAGE_SD_REMOVED,
    STORAGE_SD_PROBE_FAILED,
    STORAGE_SD_MOUNT_FAILED,
    STORAGE_SD_UNSUPPORTED,
    STORAGE_SD_READY,
} storage_sd_state_t;

typedef enum {
    STORAGE_COLLECTION_UNKNOWN,
    STORAGE_COLLECTION_EMPTY,
    STORAGE_COLLECTION_ARTIFACTS,
} storage_collection_t;

typedef struct {
    storage_sd_state_t state;
    storage_collection_t collection;
    esp_err_t error;
    esp_err_t write;
    esp_err_t read;
    esp_err_t cleanup;
    uint64_t total_bytes;
    uint64_t free_bytes;
    uint64_t attachment; // Zero means there is no confirmed card connection.
    bool read_only;
    bool busy;
    vault_artifact_state_t artifacts[VAULT_FILE_COUNT];
    bool legacy_artifact;
    bool vault_test_running;
    bool vault_test_done;
    vault_repo_result_t vault_test;
} storage_sd_snapshot_t;

// Main task only. The storage worker owns all SDMMC and filesystem operations.
void storage_sd_update(void);
void storage_sd_retry_mount(void);
storage_sd_snapshot_t storage_sd_snapshot(void);
esp_err_t storage_sd_start(bool write_test);
esp_err_t storage_vault_test_start(void);
bool storage_sd_test_pending(void);

esp_err_t storage_rtc_checkpoint_read(time_t *utc);
esp_err_t storage_rtc_checkpoint_save(time_t utc);
