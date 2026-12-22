#include "scanner.h"
#include "board_camera.h"
#include "qr_account.h"
#include "vault_crypto.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <stdlib.h>
#include <string.h>

enum { FRAME_INTERVAL_MS = 125 };
static const char *TAG = "qr_scanner";
static SemaphoreHandle_t mutex;
static uint8_t *preview;
static app_epoch_t preview_epoch;
static scanner_preview_t snapshot;
static uint64_t started_ms;

static uint64_t time_ms(void)
{
    return (uint64_t)esp_timer_get_time() / 1000;
}

bool scanner_init(void)
{
    mutex = xSemaphoreCreateMutex();
    return mutex != NULL;
}

static bool start_preview(const app_work_job_t *job, bool qvga)
{
    uint8_t *buffer = heap_caps_calloc(1, SCANNER_PREVIEW_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buffer) return false;
    xSemaphoreTake(mutex, portMAX_DELAY);
    bool ok = !preview && app_workers_job_is_current(job);
    if (ok) {
        preview = buffer;
        preview_epoch = (app_epoch_t){job->card_epoch, job->session_epoch, job->view_epoch};
        snapshot = (scanner_preview_t){.status = SCANNER_STARTING, .qvga = qvga};
        started_ms = time_ms();
    }
    xSemaphoreGive(mutex);
    if (!ok) free(buffer);
    return ok;
}

static void publish_preview(const app_work_job_t *job, const board_camera_frame_t *frame,
    scanner_status_t status, unsigned decode_ms)
{
    xSemaphoreTake(mutex, portMAX_DELAY);
    if (preview && app_workers_job_is_current(job)) {
        // A bounded nearest-neighbour viewfinder retaining the entire image.
        for (unsigned y = 0; y < SCANNER_PREVIEW_HEIGHT; y++) {
            const uint8_t *row = frame->pixels + (y * frame->height / SCANNER_PREVIEW_HEIGHT) * frame->width;
            for (unsigned x = 0; x < SCANNER_PREVIEW_WIDTH; x++)
                preview[y * SCANNER_PREVIEW_WIDTH + x] = row[x * frame->width / SCANNER_PREVIEW_WIDTH];
        }
        snapshot.status = status;
        snapshot.sequence++;
        snapshot.frames++;
        snapshot.decode_ms = decode_ms;
        uint64_t elapsed = time_ms() - started_ms;
        if (elapsed) snapshot.preview_fps_x10 = (unsigned)((uint64_t)snapshot.frames * 10000 / elapsed);
    }
    xSemaphoreGive(mutex);
}

bool scanner_preview_copy(app_epoch_t epoch, uint32_t previous_sequence,
    uint8_t out[SCANNER_PREVIEW_BYTES], scanner_preview_t *info)
{
    if (!mutex || !out || !info) return false;
    xSemaphoreTake(mutex, portMAX_DELAY);
    bool changed = preview && preview_epoch.card == epoch.card &&
        preview_epoch.session == epoch.session && preview_epoch.view == epoch.view &&
        snapshot.sequence != previous_sequence;
    if (changed) {
        memcpy(out, preview, SCANNER_PREVIEW_BYTES);
        *info = snapshot;
    }
    xSemaphoreGive(mutex);
    return changed;
}

void scanner_clear_preview(void)
{
    if (!mutex) return;
    xSemaphoreTake(mutex, portMAX_DELAY);
    uint8_t *old = preview;
    preview = NULL;
    preview_epoch = (app_epoch_t){0};
    snapshot = (scanner_preview_t){0};
    xSemaphoreGive(mutex);
    if (old) {
        vault_crypto_clear(old, SCANNER_PREVIEW_BYTES);
        free(old);
    }
}

scanner_result_t scanner_run(const app_work_job_t *job, bool qvga, totp_account_t *account)
{
    totp_account_clear(account);
    if (!mutex || !job || !account || !app_workers_job_is_current(job)) return SCANNER_CANCELLED;
    scanner_result_t result = SCANNER_FAILED;
    struct quirc *decoder = NULL;
    struct quirc_code *code = NULL;
    struct quirc_data *data = NULL;
    totp_account_t previous = {0}, found = {0};
    bool previous_valid = false;
    unsigned frames = 0, unreadable_frames = 0, invalid_frames = 0, valid_frames = 0;
    uint64_t decode_total = 0;
    uint64_t next_report = time_ms() + 2000;
    size_t min_internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    size_t min_psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    size_t width = qvga ? 320 : 640, height = qvga ? 240 : 480;
    bool camera_started = false;
    uint64_t start = time_ms();

    if (!start_preview(job, qvga)) goto done;
    decoder = quirc_new();
    code = malloc(sizeof(*code));
    data = malloc(sizeof(*data));
    if (!decoder || !code || !data || quirc_resize(decoder, (int)width, (int)height) < 0) goto done;
    if (!app_workers_job_is_current(job)) goto done;
    esp_err_t err = board_camera_start(qvga ? BOARD_CAMERA_QVGA : BOARD_CAMERA_VGA);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Camera start: %s", esp_err_to_name(err));
        goto done;
    }
    camera_started = true;
    while (app_workers_job_is_current(job)) {
        uint64_t frame_start = time_ms();
        board_camera_frame_t frame;
        err = board_camera_capture(&frame);
        if (err != ESP_OK || frame.width != width || frame.height != height) {
            ESP_LOGW(TAG, "Camera frame unavailable or wrong format");
            break;
        }
        if (!app_workers_job_is_current(job)) break;
        uint64_t decode_start = time_ms();
        qr_account_result_t decoded = qr_account_decode(decoder, code, data, frame.pixels, frame.length, &found);
        unsigned duration = (unsigned)(time_ms() - decode_start);
        decode_total += duration;
        frames++;
        if (decoded == QR_ACCOUNT_UNREADABLE) unreadable_frames++;
        if (decoded == QR_ACCOUNT_INVALID) invalid_frames++;
        if (decoded == QR_ACCOUNT_VALID) valid_frames++;
        if (time_ms() >= next_report) {
            ESP_LOGI(TAG, "%ux%u: frames=%u unreadable=%u unsupported=%u valid=%u last_decode=%u ms",
                     (unsigned)width, (unsigned)height, frames, unreadable_frames,
                     invalid_frames, valid_frames, duration);
            next_report = time_ms() + 2000;
        }
        size_t internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        size_t psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (internal < min_internal) min_internal = internal;
        if (psram < min_psram) min_psram = psram;
        scanner_status_t status = SCANNER_SEARCHING;
        if (decoded == QR_ACCOUNT_VALID) {
            if (previous_valid && !memcmp(&previous, &found, sizeof(found))) {
                *account = found;
                result = SCANNER_FOUND;
                break;
            }
            previous = found;
            previous_valid = true;
            status = SCANNER_HOLD_STEADY;
        } else {
            totp_account_clear(&previous);
            previous_valid = false;
            if (decoded == QR_ACCOUNT_UNREADABLE) status = SCANNER_UNREADABLE_QR;
            else if (decoded == QR_ACCOUNT_INVALID) status = SCANNER_INVALID_QR;
            else if (decoded == QR_ACCOUNT_MULTIPLE) status = SCANNER_MULTIPLE_QR;
        }
        totp_account_clear(&found);
        publish_preview(job, &frame, status, duration);
        uint64_t elapsed = time_ms() - frame_start;
        if (elapsed < FRAME_INTERVAL_MS) vTaskDelay(pdMS_TO_TICKS(FRAME_INTERVAL_MS - elapsed));
        else vTaskDelay(1);
    }
done:
    if (camera_started) {
        esp_err_t stopped = board_camera_stop();
        if (stopped != ESP_OK) {
            ESP_LOGW(TAG, "Camera stop: %s", esp_err_to_name(stopped));
            result = SCANNER_FAILED;
        }
    }
    if (decoder) {
        int w, h;
        uint8_t *image = quirc_begin(decoder, &w, &h);
        if (image && w > 0 && h > 0) vault_crypto_clear(image, (size_t)w * (size_t)h);
        quirc_destroy(decoder);
    }
    if (code) {
        vault_crypto_clear(code, sizeof(*code));
        free(code);
    }
    if (data) {
        vault_crypto_clear(data, sizeof(*data));
        free(data);
    }
    totp_account_clear(&previous);
    totp_account_clear(&found);
    scanner_clear_preview();
    if (!app_workers_job_is_current(job)) result = SCANNER_CANCELLED;
    if (result != SCANNER_FOUND) totp_account_clear(account);
    ESP_LOGI(TAG, "%ux%u scan: %u frames, %llu ms, average decode %u ms, status %d",
             (unsigned)width, (unsigned)height, frames, (unsigned long long)(time_ms() - start),
             frames ? (unsigned)(decode_total / frames) : 0, (int)result);
    ESP_LOGI(TAG, "Minimum sampled internal=%u PSRAM=%u bytes, worker stack reserve=%u bytes",
             (unsigned)min_internal, (unsigned)min_psram, (unsigned)uxTaskGetStackHighWaterMark(NULL));
    return result;
}
