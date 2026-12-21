#pragma once

#include "app_workers.h"
#include "storage.h"

typedef struct {
    uint64_t attachment;
    bool reinitialize;
    bool refresh;
} sd_volume_request_t;

typedef struct {
    storage_sd_snapshot_t snapshot;
    uint64_t checked_at_ms;
} sd_volume_result_t;

// Both handlers run on the common storage lane.
void sd_volume_service(const app_work_job_t *job, app_work_result_t *out);
void sd_volume_classify(const app_work_job_t *job, app_work_result_t *out);
