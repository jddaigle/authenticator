#include "app_workers.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

typedef enum {
    LANE_IDLE,
    LANE_QUEUED,
    LANE_RUNNING,
    LANE_READY,
} lane_state_t;

typedef struct {
    TaskHandle_t task;
    lane_state_t state;
    app_work_kind_t kind;
    app_work_handler_t handler;
    union {
        app_work_job_t job;
        app_work_result_t result;
    } item;
} worker_lane_t;

enum {
    STORAGE_LANE,
    CAMERA_LANE,
    KDF_LANE,
    LANE_COUNT,
};

static worker_lane_t lanes[LANE_COUNT];
static portMUX_TYPE lane_lock = portMUX_INITIALIZER_UNLOCKED;
static uint64_t active_card;
static uint64_t active_session;
static uint64_t active_view;
static bool initialized;

void app_workers_clear(void *buffer, size_t size)
{
    volatile uint8_t *bytes = buffer;
    for (size_t i = 0; i < size; i++) {
        bytes[i] = 0;
    }
}

static worker_lane_t *lane_for(app_work_kind_t kind)
{
    switch (kind) {
    case APP_WORK_STORAGE_READ:
    case APP_WORK_STORAGE_WRITE:
    case APP_WORK_STORAGE_DIAGNOSTIC_READ:
    case APP_WORK_STORAGE_DIAGNOSTIC_WRITE:
        return &lanes[STORAGE_LANE];
    case APP_WORK_CAMERA:
        return &lanes[CAMERA_LANE];
    case APP_WORK_KDF:
    case APP_WORK_KDF_DIAGNOSTIC:
        return &lanes[KDF_LANE];
    }
    return NULL;
}

static bool is_diagnostic(app_work_kind_t kind)
{
    return kind == APP_WORK_STORAGE_DIAGNOSTIC_READ ||
           kind == APP_WORK_STORAGE_DIAGNOSTIC_WRITE ||
           kind == APP_WORK_KDF_DIAGNOSTIC;
}

static bool same_family(app_work_kind_t first, app_work_kind_t second)
{
    // Calls already share a lane, so only the diagnostic/application families can differ.
    return is_diagnostic(first) == is_diagnostic(second);
}

static bool matches_active(uint64_t card, uint64_t session, uint64_t view)
{
    return card == active_card && session == active_session && view == active_view;
}

static void release_lane(worker_lane_t *lane)
{
    app_workers_clear(&lane->item, sizeof(lane->item));
    lane->handler = NULL;
    lane->state = LANE_IDLE;
}

bool app_workers_job_is_current(const app_work_job_t *job)
{
    if (!job) {
        return false;
    }
    portENTER_CRITICAL(&lane_lock);
    bool current = matches_active(job->card_epoch, job->session_epoch, job->view_epoch);
    portEXIT_CRITICAL(&lane_lock);
    return current;
}

static void run_lane(void *argument)
{
    worker_lane_t *lane = argument;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        app_work_job_t job;
        app_work_handler_t handler = NULL;
        portENTER_CRITICAL(&lane_lock);
        if (lane->state == LANE_QUEUED) {
            job = lane->item.job;
            handler = lane->handler;
            app_workers_clear(&lane->item, sizeof(lane->item));
            lane->handler = NULL;
            lane->state = LANE_RUNNING;
        }
        portEXIT_CRITICAL(&lane_lock);
        if (!handler) {
            continue;
        }

        app_work_result_t result = {0};
        if (app_workers_job_is_current(&job)) {
            handler(&job, &result);
        }
        result.kind = job.kind;
        result.card_epoch = job.card_epoch;
        result.session_epoch = job.session_epoch;
        result.view_epoch = job.view_epoch;
        if (result.size > sizeof(result.bytes)) {
            result.size = 0;
        }
        app_workers_clear(result.bytes + result.size, sizeof(result.bytes) - result.size);
        app_workers_clear(&job, sizeof(job));

        portENTER_CRITICAL(&lane_lock);
        if (matches_active(result.card_epoch, result.session_epoch, result.view_epoch)) {
            lane->item.result = result;
            lane->state = LANE_READY;
        } else {
            release_lane(lane);
        }
        portEXIT_CRITICAL(&lane_lock);
        app_workers_clear(&result, sizeof(result));
    }
}

bool app_workers_init(void)
{
    if (initialized) {
        return true;
    }
    static const char *const names[LANE_COUNT] = {"app_storage", "app_camera", "app_kdf"};
    for (size_t i = 0; i < LANE_COUNT; i++) {
        // Each lane runs at the main task's priority and blocks between jobs.
        // FatFs file objects and long-filename routines need additional stack.
        uint32_t stack_bytes = 6144;
        if (i == STORAGE_LANE) stack_bytes = 12288;
        if (i == CAMERA_LANE) stack_bytes = 24576; // quirc decode and ECC scratch
        if (xTaskCreate(run_lane, names[i], stack_bytes, &lanes[i], tskIDLE_PRIORITY + 1,
                        &lanes[i].task) != pdPASS) {
            for (size_t started = 0; started < i; started++) {
                vTaskDelete(lanes[started].task);
                lanes[started].task = NULL;
            }
            return false;
        }
    }
    initialized = true;
    return true;
}

void app_workers_set_epochs(uint64_t card_epoch, uint64_t session_epoch, uint64_t view_epoch)
{
    portENTER_CRITICAL(&lane_lock);
    if (!matches_active(card_epoch, session_epoch, view_epoch)) {
        active_card = card_epoch;
        active_session = session_epoch;
        active_view = view_epoch;
        for (size_t i = 0; i < LANE_COUNT; i++) {
            // An active handler owns this lane until it finishes cleanup. It
            // will see the new epochs the next time it checks cancellation.
            if (lanes[i].state == LANE_QUEUED || lanes[i].state == LANE_READY) {
                release_lane(&lanes[i]);
            }
        }
    }
    portEXIT_CRITICAL(&lane_lock);
}

bool app_workers_submit(app_work_kind_t kind, app_work_handler_t handler,
                        const void *input, size_t input_size)
{
    worker_lane_t *lane = lane_for(kind);
    if (!initialized || !lane || !handler || input_size > APP_WORK_BYTES ||
        (!input && input_size != 0)) {
        return false;
    }

    portENTER_CRITICAL(&lane_lock);
    if (lane->state != LANE_IDLE) {
        portEXIT_CRITICAL(&lane_lock);
        return false;
    }
    app_work_job_t *job = &lane->item.job;
    job->kind = kind;
    job->card_epoch = active_card;
    job->session_epoch = active_session;
    job->view_epoch = active_view;
    job->size = input_size;
    if (input_size != 0) {
        memcpy(job->bytes, input, input_size);
    }
    lane->handler = handler;
    lane->kind = kind;
    lane->state = LANE_QUEUED;
    portEXIT_CRITICAL(&lane_lock);
    xTaskNotifyGive(lane->task);
    return true;
}

bool app_workers_poll(app_work_kind_t kind, app_work_result_t *out)
{
    worker_lane_t *lane = lane_for(kind);
    if (!lane || !out) {
        return false;
    }
    portENTER_CRITICAL(&lane_lock);
    bool ready = lane->state == LANE_READY && same_family(kind, lane->kind);
    if (ready) {
        *out = lane->item.result;
        release_lane(lane);
    }
    portEXIT_CRITICAL(&lane_lock);
    return ready;
}

bool app_workers_pending(app_work_kind_t kind)
{
    worker_lane_t *lane = lane_for(kind);
    if (!lane) {
        return false;
    }
    portENTER_CRITICAL(&lane_lock);
    bool pending = lane->state != LANE_IDLE && same_family(kind, lane->kind);
    portEXIT_CRITICAL(&lane_lock);
    return pending;
}
