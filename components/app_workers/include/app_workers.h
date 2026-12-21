#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#define APP_WORK_ALIGN alignas(max_align_t)
#else
#define APP_WORK_ALIGN _Alignas(max_align_t)
#endif

enum { APP_WORK_BYTES = 128 };

typedef enum {
    APP_WORK_STORAGE_READ,
    APP_WORK_STORAGE_WRITE,
    APP_WORK_CAMERA,
    APP_WORK_KDF,
    APP_WORK_STORAGE_DIAGNOSTIC_READ,
    APP_WORK_STORAGE_DIAGNOSTIC_WRITE,
    APP_WORK_KDF_DIAGNOSTIC,
} app_work_kind_t;

typedef struct {
    app_work_kind_t kind;
    uint64_t card_epoch;
    uint64_t session_epoch;
    uint64_t view_epoch;
    size_t size;
    APP_WORK_ALIGN uint8_t bytes[APP_WORK_BYTES];
} app_work_job_t;

typedef struct {
    app_work_kind_t kind;
    uint64_t card_epoch;
    uint64_t session_epoch;
    uint64_t view_epoch;
    size_t size;
    APP_WORK_ALIGN uint8_t bytes[APP_WORK_BYTES];
} app_work_result_t;

#undef APP_WORK_ALIGN

// The handler runs on the worker. Read job->bytes, and set result->size after
// writing up to APP_WORK_BYTES to result->bytes. Buffers are owned by the worker
// and expire when the handler returns. Pass inline data without borrowed
// pointers. Clear any sensitive handler-local copies before returning.
typedef void (*app_work_handler_t)(const app_work_job_t *job, app_work_result_t *result);

// Init, set epochs, submit and poll are main-task operations. Submit and poll
// never wait for work to finish. One outstanding item per lane includes queued,
// active and unread work. Reads and writes use the same storage lane.
bool app_workers_init(void);
void app_workers_set_epochs(uint64_t card_epoch, uint64_t session_epoch, uint64_t view_epoch);
bool app_workers_submit(app_work_kind_t kind, app_work_handler_t handler,
                        const void *input, size_t input_size);
// Diagnostic storage and KDF jobs share their corresponding application lane.
// Poll and pending see only work in the caller's family. Either read or write
// kind in a family selects that family's work, and result kind identifies the
// actual operation. A false poll leaves out untouched.
bool app_workers_poll(app_work_kind_t kind, app_work_result_t *out);
bool app_workers_pending(app_work_kind_t kind);

// Call from a handler before hardware access and each irreversible step.
// Invalidation cancels queued work and prevents stale result delivery. It
// cannot undo I/O already in progress. Storage handlers must keep mount and
// media identity for the lifetime of a job and never reopen a replacement card.
bool app_workers_job_is_current(const app_work_job_t *job);

// The caller owns its input and polled result copies and must clear sensitive
// data in these copies once consumed.
void app_workers_clear(void *buffer, size_t size);

#ifdef __cplusplus
}
#endif
