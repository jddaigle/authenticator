#include "quirc.h"
#include "scanner.h"
#include "board_camera.h"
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
static bool capture_requested;
static scanner_image_controls_t requested_controls = SCANNER_DEFAULT_IMAGE_CONTROLS;
static bool controls_pending;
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
        snapshot = (scanner_preview_t){.status = SCANNER_STARTING, .qvga = qvga, .controls = requested_controls};
        capture_requested = false;
        controls_pending = true;
        started_ms = time_ms();
    }
    xSemaphoreGive(mutex);
    if (!ok) free(buffer);
    return ok;
}

static bool publish_preview(const app_work_job_t *job, const uint8_t *image, size_t length)
{
    xSemaphoreTake(mutex, portMAX_DELAY);
    bool capture = false;
    if (preview && app_workers_job_is_current(job)) {
        memcpy(preview, image, length);
        if (snapshot.status == SCANNER_STARTING) snapshot.status = SCANNER_READY;
        snapshot.sequence++;
        snapshot.frames++;
        uint64_t elapsed = time_ms() - started_ms;
        if (elapsed) snapshot.preview_fps_x10 = (unsigned)((uint64_t)snapshot.frames * 10000 / elapsed);
        // Let newly requested sensor adjustments reach the next frame before
        // decoding a queued shutter request.
        capture = capture_requested && !controls_pending;
        if (capture) capture_requested = false;
    }
    xSemaphoreGive(mutex);
    return capture;
}

bool scanner_request_capture(app_epoch_t epoch)
{
    if (!mutex) return false;
    xSemaphoreTake(mutex, portMAX_DELAY);
    bool ready = preview && snapshot.sequence && snapshot.status != SCANNER_ANALYZING &&
        preview_epoch.card == epoch.card && preview_epoch.session == epoch.session &&
        preview_epoch.view == epoch.view;
    if (ready) {
        capture_requested = true;
        snapshot.status = SCANNER_ANALYZING;
        snapshot.sequence++;
    }
    xSemaphoreGive(mutex);
    return ready;
}

bool scanner_set_image_controls(app_epoch_t epoch, scanner_image_controls_t controls)
{
    if (!mutex || controls.brightness < -3 || controls.brightness > 3 ||
        controls.contrast < -3 || controls.contrast > 3 ||
        controls.exposure < -5 || controls.exposure > 5) return false;
    xSemaphoreTake(mutex, portMAX_DELAY);
    bool ready = preview && snapshot.sequence && app_epoch_equal(preview_epoch, epoch);
    if (ready) {
        requested_controls = controls;
        snapshot.controls = controls;
        snapshot.controls_error = false;
        controls_pending = true;
    }
    xSemaphoreGive(mutex);
    return ready;
}

static void apply_image_controls(const app_work_job_t *job)
{
    xSemaphoreTake(mutex, portMAX_DELAY);
    bool pending = preview && controls_pending && app_workers_job_is_current(job);
    scanner_image_controls_t controls = requested_controls;
    if (pending) controls_pending = false;
    xSemaphoreGive(mutex);
    if (!pending) return;

    esp_err_t result = board_camera_set_image_controls(controls.brightness, controls.contrast, controls.exposure);
    xSemaphoreTake(mutex, portMAX_DELAY);
    if (preview && !controls_pending && app_workers_job_is_current(job))
        snapshot.controls_error = result != ESP_OK;
    xSemaphoreGive(mutex);
    if (result != ESP_OK) ESP_LOGW(TAG, "Camera image controls: %s", esp_err_to_name(result));
}

static void publish_result(const app_work_job_t *job, scanner_status_t status, unsigned duration)
{
    xSemaphoreTake(mutex, portMAX_DELAY);
    if (preview && app_workers_job_is_current(job)) {
        snapshot.status = status;
        snapshot.decode_ms = duration;
        snapshot.sequence++;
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
        size_t width = snapshot.qvga ? SCANNER_QVGA_PREVIEW_WIDTH : SCANNER_PREVIEW_WIDTH;
        memcpy(out, preview, width * SCANNER_PREVIEW_HEIGHT);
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
    capture_requested = false;
    controls_pending = false;
    xSemaphoreGive(mutex);
    if (old) {
        vault_crypto_clear(old, SCANNER_PREVIEW_BYTES);
        free(old);
    }
}

scanner_result_t scanner_run(const app_work_job_t *job, bool qvga, void *output,
    size_t output_size, qr_payload_parser_t parse)
{
    vault_crypto_clear(output, output_size);
    if (!mutex || !job || !output || !parse || !app_workers_job_is_current(job)) return SCANNER_CANCELLED;
    scanner_result_t result = SCANNER_FAILED;
    struct quirc *decoder = NULL;
    struct quirc_code *code = NULL;
    struct quirc_data *data = NULL;
    uint8_t *image = NULL;
    unsigned frames = 0, captures = 0;
    uint64_t decode_total = 0;
    size_t min_internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    size_t min_psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    size_t width = qvga ? 320 : 640, height = qvga ? 240 : 480;
    size_t image_bytes = height * SCANNER_PREVIEW_HEIGHT;
    bool camera_started = false;
    uint64_t start = time_ms();

    if (!start_preview(job, qvga)) goto done;
    decoder = quirc_new();
    code = malloc(sizeof(*code));
    data = malloc(sizeof(*data));
    image = heap_caps_malloc(image_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!decoder || !code || !data || !image ||
        quirc_resize(decoder, (int)height, SCANNER_PREVIEW_HEIGHT) < 0) goto done;
    if (!app_workers_job_is_current(job)) goto done;
    esp_err_t err = board_camera_start(qvga ? BOARD_CAMERA_QVGA : BOARD_CAMERA_VGA);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Camera start: %s", esp_err_to_name(err));
        goto done;
    }
    camera_started = true;
    while (app_workers_job_is_current(job)) {
        uint64_t frame_start = time_ms();
        apply_image_controls(job);
        board_camera_frame_t frame;
        err = board_camera_capture(&frame);
        if (err != ESP_OK || frame.width != width || frame.height != height) {
            ESP_LOGW(TAG, "Camera frame unavailable or wrong format");
            break;
        }
        if (!app_workers_job_is_current(job)) break;
        frames++;
        scanner_image_rotate_ccw(frame.pixels, frame.width, frame.height, image);
        bool capture = publish_preview(job, image, image_bytes);
        if (capture && app_workers_job_is_current(job)) {
            uint64_t decode_start = time_ms();
            qr_account_result_t decoded = qr_payload_decode(decoder, code, data, image, image_bytes,
                                                            output, output_size, parse);
            unsigned duration = (unsigned)(time_ms() - decode_start);
            decode_total += duration;
            captures++;
            ESP_LOGI(TAG, "%ux%u capture %u: decode %u ms, status %d",
                     (unsigned)width, (unsigned)height, captures, duration, (int)decoded);
            if (decoded == QR_ACCOUNT_VALID) {
                result = SCANNER_FOUND;
                break;
            }
            scanner_status_t status = SCANNER_NO_QR;
            if (decoded == QR_ACCOUNT_UNREADABLE) status = SCANNER_UNREADABLE_QR;
            else if (decoded == QR_ACCOUNT_INVALID) status = SCANNER_INVALID_QR;
            else if (decoded == QR_ACCOUNT_MULTIPLE) status = SCANNER_MULTIPLE_QR;
            publish_result(job, status, duration);
        }
        size_t internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        size_t psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (internal < min_internal) min_internal = internal;
        if (psram < min_psram) min_psram = psram;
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
    if (image) {
        vault_crypto_clear(image, image_bytes);
        free(image);
    }
    scanner_clear_preview();
    if (!app_workers_job_is_current(job)) result = SCANNER_CANCELLED;
    if (result != SCANNER_FOUND) vault_crypto_clear(output, output_size);
    ESP_LOGI(TAG, "%ux%u scan: %u frames, %u captures, %llu ms, average decode %u ms, status %d",
             (unsigned)width, (unsigned)height, frames, captures, (unsigned long long)(time_ms() - start),
             captures ? (unsigned)(decode_total / captures) : 0, (int)result);
    ESP_LOGI(TAG, "Minimum sampled internal=%u PSRAM=%u bytes, worker stack reserve=%u bytes",
             (unsigned)min_internal, (unsigned)min_psram, (unsigned)uxTaskGetStackHighWaterMark(NULL));
    return result;
}
