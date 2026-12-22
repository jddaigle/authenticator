#pragma once

#include "app_workers.h"
#include "storage.h"

typedef struct {
    uint64_t attachment;
    bool reinitialize;
    bool refresh;
    bool vault_test;
} sd_volume_request_t;

typedef struct {
    storage_sd_snapshot_t snapshot;
    uint64_t checked_at_ms;
    uint64_t retry_delay_ms;
    bool device_registered;
    bool classification_ok;
} sd_volume_result_t;

// Both handlers run on the common storage lane.
void sd_volume_service(const app_work_job_t *job, app_work_result_t *out);
void sd_volume_classify(const app_work_job_t *job, app_work_result_t *out);

// Main-task observation of successful, worker-side status checks.
bool sd_volume_health(uint64_t attachment, uint64_t *checked_at_ms);
