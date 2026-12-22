#pragma once

#include "app_workers.h"
#include "totp.h"

enum { SCANNER_PREVIEW_WIDTH = 240, SCANNER_PREVIEW_HEIGHT = 180,
       SCANNER_PREVIEW_BYTES = SCANNER_PREVIEW_WIDTH * SCANNER_PREVIEW_HEIGHT };

typedef enum {
    SCANNER_STARTING,
    SCANNER_SEARCHING,
    SCANNER_UNREADABLE_QR,
    SCANNER_INVALID_QR,
    SCANNER_MULTIPLE_QR,
    SCANNER_HOLD_STEADY,
    SCANNER_UNAVAILABLE,
} scanner_status_t;

typedef enum {
    SCANNER_FOUND,
    SCANNER_FAILED,
    SCANNER_CANCELLED,
} scanner_result_t;

typedef struct {
    scanner_status_t status;
    bool qvga;
    uint32_t sequence;
    unsigned frames;
    unsigned preview_fps_x10;
    unsigned decode_ms;
} scanner_preview_t;

bool scanner_init(void);
// Worker only. Runs until a valid account appears twice, failure or epoch
// invalidation. Returns a decoded account, never raw QR text.
scanner_result_t scanner_run(const app_work_job_t *job, bool qvga, totp_account_t *account);
// Main task only. Preview is a bounded grayscale copy valid only for the
// supplied scan epoch. Return false when no preview has been published.
bool scanner_preview_copy(app_epoch_t epoch, uint32_t previous_sequence,
    uint8_t out[SCANNER_PREVIEW_BYTES], scanner_preview_t *info);
void scanner_clear_preview(void);
