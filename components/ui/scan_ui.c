#include "scan_ui.h"
#include "collection_ui.h"
#include "scanner.h"
#include "app_controller.h"
#include "vault_crypto.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include <stdio.h>
#include <stdlib.h>

static lv_obj_t *canvas, *message, *metrics;
static uint8_t *gray;
static lv_color_t *pixels;
static uint32_t sequence;
static uint64_t next_update;

static lv_obj_t *label(lv_obj_t *parent, const char *text)
{
    lv_obj_t *object = lv_label_create(parent);
    lv_obj_set_width(object, LV_PCT(100));
    lv_label_set_long_mode(object, LV_LABEL_LONG_WRAP);
    lv_label_set_text(object, text);
    return object;
}

static void event_clicked(lv_event_t *event)
{
    app_controller_dispatch((app_event_t){.kind = (app_event_kind_t)(uintptr_t)lv_event_get_user_data(event)}, NULL);
    collection_ui_redraw();
}

static void button(lv_obj_t *parent, const char *text, app_event_kind_t event)
{
    lv_obj_t *object = lv_btn_create(parent);
    lv_obj_set_size(object, LV_PCT(100), 44);
    lv_obj_set_style_bg_color(object, lv_color_hex(0x252B32), 0);
    lv_obj_set_style_radius(object, 7, 0);
    lv_obj_t *caption = lv_label_create(object);
    lv_label_set_text(caption, text);
    lv_obj_center(caption);
    lv_obj_add_event_cb(object, event_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)event);
}

void scan_ui_clear(void)
{
    vault_crypto_clear(gray, SCANNER_PREVIEW_BYTES);
    vault_crypto_clear(pixels, SCANNER_PREVIEW_BYTES * sizeof(*pixels));
    if (canvas) lv_obj_invalidate(canvas);
}

void scan_ui_before_render(void)
{
    scan_ui_clear();
    if (canvas) {
        lv_img_cache_invalidate_src(lv_canvas_get_img(canvas));
        lv_obj_del(canvas);
    }
    free(gray);
    free(pixels);
    gray = NULL;
    pixels = NULL;
    canvas = message = metrics = NULL;
    sequence = 0;
    next_update = 0;
}

void scan_ui_render(lv_obj_t *parent, bool qvga)
{
    label(parent, qvga ? "Scan TOTP QR · QVGA" : "Scan TOTP QR · VGA");
    gray = heap_caps_malloc(SCANNER_PREVIEW_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    pixels = heap_caps_calloc(SCANNER_PREVIEW_BYTES, sizeof(*pixels), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (gray && pixels) {
        canvas = lv_canvas_create(parent);
        lv_canvas_set_buffer(canvas, pixels, SCANNER_PREVIEW_WIDTH, SCANNER_PREVIEW_HEIGHT, LV_IMG_CF_TRUE_COLOR);
        message = label(parent, "Starting camera...");
        metrics = label(parent, "");
    } else {
        label(parent, "Preview memory unavailable. Use manual entry.");
    }
    button(parent, "Manual entry", APP_EVENT_START_ACCOUNT_MANUAL);
    button(parent, "Cancel", APP_EVENT_CANCEL);
}

void scan_ui_update(void)
{
    if (!canvas || !gray || !pixels) return;
    const app_session_t *session = app_controller_session();
    if (session->state != APP_STATE_SCAN_ACCOUNT || !session->authenticated) return;
    uint64_t now = (uint64_t)esp_timer_get_time() / 1000;
    if (now < next_update) return;
    next_update = now + 100;
    scanner_preview_t info;
    if (!scanner_preview_copy(session->epoch, sequence, gray, &info)) return;
    sequence = info.sequence;
    for (size_t i = 0; i < SCANNER_PREVIEW_BYTES; i++)
        pixels[i] = lv_color_make(gray[i], gray[i], gray[i]);
    vault_crypto_clear(gray, SCANNER_PREVIEW_BYTES);
    lv_img_cache_invalidate_src(lv_canvas_get_img(canvas));
    lv_obj_invalidate(canvas);
    const char *text = "Center one TOTP QR in the preview.";
    switch (info.status) {
    case SCANNER_UNREADABLE_QR: text = "QR unreadable. Fit the whole code in view and hold steady."; break;
    case SCANNER_INVALID_QR: text = "Decoded QR is not a valid TOTP setup code."; break;
    case SCANNER_MULTIPLE_QR: text = "Show only one QR code."; break;
    case SCANNER_HOLD_STEADY: text = "QR found. Hold steady..."; break;
    default: break;
    }
    lv_label_set_text(message, text);
    lv_label_set_text_fmt(metrics, "%u.%u fps · Decode %u ms",
        info.preview_fps_x10 / 10, info.preview_fps_x10 % 10, info.decode_ms);
}
