#pragma once

#include "app_workers.h"
#include "qr_account.h"
#include "scanner_image.h"

typedef enum {
    SCANNER_STARTING,
    SCANNER_READY,
    SCANNER_ANALYZING,
    SCANNER_NO_QR,
    SCANNER_UNREADABLE_QR,
    SCANNER_INVALID_QR,
    SCANNER_MULTIPLE_QR,
} scanner_status_t;

typedef enum {
    SCANNER_FOUND,
    SCANNER_FAILED,
    SCANNER_CANCELLED,
} scanner_result_t;

typedef struct {
    int brightness;
    int contrast;
    int exposure;
} scanner_image_controls_t;

#define SCANNER_DEFAULT_IMAGE_CONTROLS { .brightness = -3, .contrast = 1, .exposure = -4 }

typedef struct {
    scanner_status_t status;
    bool qvga;
    uint32_t sequence;
    unsigned frames;
    unsigned preview_fps_x10;
    unsigned decode_ms;
    scanner_image_controls_t controls;
    bool controls_error;
} scanner_preview_t;

bool scanner_init(void);
// Worker only. Streams previews and decodes one frame per capture request.
// Stops on successful decoding, camera failure or epoch invalidation.
scanner_result_t scanner_run(const app_work_job_t *job, bool qvga, void *output,
    size_t output_size, qr_payload_parser_t parse);
// Main task only. Request one capture for the current, ready scan epoch.
bool scanner_request_capture(app_epoch_t epoch);
// Main task only. Queue the latest sensor settings for the current scan.
bool scanner_set_image_controls(app_epoch_t epoch, scanner_image_controls_t controls);
// Main task only. Preview is a bounded grayscale copy valid only for the
// supplied scan epoch. Return false when no preview has been published.
bool scanner_preview_copy(app_epoch_t epoch, uint32_t previous_sequence,
    uint8_t out[SCANNER_PREVIEW_BYTES], scanner_preview_t *info);
void scanner_clear_preview(void);
