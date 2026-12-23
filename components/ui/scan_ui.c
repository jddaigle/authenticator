#include "scan_ui.h"
#include "landscape_layout.h"
#include "collection_ui.h"
#include "scanner.h"
#include "app_controller.h"
#include "vault_crypto.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include <stdio.h>
#include <stdlib.h>

static lv_obj_t *canvas, *message, *metrics, *capture_button;
static lv_obj_t *tune_button, *tune_panel;
static lv_obj_t *brightness_slider, *contrast_slider, *exposure_slider;
static lv_obj_t *brightness_value, *contrast_value, *exposure_value;
static bool controls_loaded;
static uint8_t *gray;
static lv_color_t *pixels;
static uint32_t sequence;
static uint64_t next_update;

static lv_obj_t *overlay_label(lv_obj_t *parent, const char *text, lv_coord_t width)
{
    lv_obj_t *object = lv_label_create(parent);
    lv_obj_set_width(object, width);
    lv_label_set_long_mode(object, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(object, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_color(object, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(object, LV_OPA_70, 0);
    lv_obj_set_style_pad_all(object, 5, 0);
    lv_obj_set_style_radius(object, 6, 0);
    lv_label_set_text(object, text);
    return object;
}

static void event_clicked(lv_event_t *event)
{
    app_controller_dispatch((app_event_t){.kind = (app_event_kind_t)(uintptr_t)lv_event_get_user_data(event)}, NULL);
    collection_ui_redraw();
}

static lv_obj_t *button(lv_obj_t *parent, const char *text, app_event_kind_t event)
{
    return ui_button(parent, text, event_clicked, (void *)(uintptr_t)event);
}

static bool scanning(const app_session_t *session)
{
    return session->state == APP_STATE_RECOVERY_SCAN ||
        (session->state == APP_STATE_SCAN_ACCOUNT && session->authenticated);
}

static void capture_clicked(lv_event_t *event)
{
    (void)event;
    const app_session_t *session = app_controller_session();
    if (scanning(session) && scanner_request_capture(session->epoch)) {
        lv_obj_add_state(capture_button, LV_STATE_DISABLED);
        lv_label_set_text(message, "Analyzing captured QR...");
        lv_obj_clear_flag(message, LV_OBJ_FLAG_HIDDEN);
    }
}

static void show_controls(scanner_image_controls_t controls)
{
    lv_slider_set_value(brightness_slider, controls.brightness, LV_ANIM_OFF);
    lv_slider_set_value(contrast_slider, controls.contrast, LV_ANIM_OFF);
    lv_slider_set_value(exposure_slider, controls.exposure, LV_ANIM_OFF);
    lv_label_set_text_fmt(brightness_value, "Brightness  %+d", controls.brightness);
    lv_label_set_text_fmt(contrast_value, "Contrast  %+d", controls.contrast);
    lv_label_set_text_fmt(exposure_value, "Exposure  %+d", controls.exposure);
}

static void controls_changed(lv_event_t *event)
{
    (void)event;
    if (!controls_loaded) return;
    scanner_image_controls_t controls = {
        .brightness = lv_slider_get_value(brightness_slider),
        .contrast = lv_slider_get_value(contrast_slider),
        .exposure = lv_slider_get_value(exposure_slider),
    };
    if (scanner_set_image_controls(app_controller_session()->epoch, controls)) show_controls(controls);
}

static void reset_controls(lv_event_t *event)
{
    (void)event;
    scanner_image_controls_t controls = SCANNER_DEFAULT_IMAGE_CONTROLS;
    if (scanner_set_image_controls(app_controller_session()->epoch, controls)) show_controls(controls);
}

static void toggle_controls(lv_event_t *event)
{
    (void)event;
    if (lv_obj_has_flag(tune_panel, LV_OBJ_FLAG_HIDDEN)) lv_obj_clear_flag(tune_panel, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(tune_panel, LV_OBJ_FLAG_HIDDEN);
}

static lv_obj_t *control_slider(lv_obj_t *parent, lv_obj_t **value, const char *text, int limit)
{
    *value = lv_label_create(parent);
    lv_label_set_text(*value, text);
    lv_obj_t *slider = lv_slider_create(parent);
    lv_obj_set_size(slider, LV_PCT(100), 12);
    lv_slider_set_range(slider, -limit, limit);
    lv_slider_set_value(slider, 0, LV_ANIM_OFF);
    lv_obj_set_ext_click_area(slider, 10);
    lv_obj_add_event_cb(slider, controls_changed, LV_EVENT_VALUE_CHANGED, NULL);
    return slider;
}

static void create_image_controls(lv_obj_t *body)
{
    tune_button = ui_button(body, LV_SYMBOL_SETTINGS, toggle_controls, NULL);
    lv_obj_set_size(tune_button, 54, 42);
    lv_obj_align(tune_button, LV_ALIGN_BOTTOM_LEFT, 8, -8);
    lv_obj_add_state(tune_button, LV_STATE_DISABLED);

    tune_panel = ui_flow(body, LV_FLEX_FLOW_COLUMN, 218, LV_SIZE_CONTENT, 8);
    lv_obj_set_style_bg_color(tune_panel, lv_color_hex(0x101216), 0);
    lv_obj_set_style_bg_opa(tune_panel, LV_OPA_90, 0);
    lv_obj_set_style_radius(tune_panel, 8, 0);
    lv_obj_set_style_pad_all(tune_panel, 12, 0);
    lv_obj_align(tune_panel, LV_ALIGN_TOP_LEFT, 8, 56);
    brightness_slider = control_slider(tune_panel, &brightness_value, "Brightness  +0", 3);
    contrast_slider = control_slider(tune_panel, &contrast_value, "Contrast  +0", 3);
    exposure_slider = control_slider(tune_panel, &exposure_value, "Exposure  +0", 5);
    lv_obj_t *reset = ui_button(tune_panel, "Reset", reset_controls, NULL);
    lv_obj_set_height(reset, 36);
    lv_obj_add_flag(tune_panel, LV_OBJ_FLAG_HIDDEN);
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
    canvas = message = metrics = capture_button = NULL;
    tune_button = tune_panel = NULL;
    brightness_slider = contrast_slider = exposure_slider = NULL;
    brightness_value = contrast_value = exposure_value = NULL;
    controls_loaded = false;
    sequence = 0;
    next_update = 0;
}

void scan_ui_render(lv_obj_t *parent, bool qvga)
{
    lv_obj_t *body = lv_obj_create(parent);
    lv_obj_remove_style_all(body);
    lv_obj_set_size(body, SCANNER_PREVIEW_WIDTH, SCANNER_PREVIEW_HEIGHT);
    lv_obj_set_style_bg_color(body, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(body, LV_OPA_COVER, 0);
    lv_obj_clear_flag(body, LV_OBJ_FLAG_SCROLLABLE);
    gray = heap_caps_malloc(SCANNER_PREVIEW_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    pixels = heap_caps_calloc(SCANNER_PREVIEW_BYTES, sizeof(*pixels), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (gray && pixels) {
        canvas = lv_canvas_create(body);
        lv_canvas_set_buffer(canvas, pixels, qvga ? SCANNER_QVGA_PREVIEW_WIDTH : SCANNER_PREVIEW_WIDTH,
                             SCANNER_PREVIEW_HEIGHT, LV_IMG_CF_TRUE_COLOR);
        lv_obj_center(canvas);
        lv_obj_clear_flag(canvas, LV_OBJ_FLAG_CLICKABLE);

        capture_button = lv_btn_create(body);
        lv_obj_set_size(capture_button, 66, 66);
        lv_obj_set_style_radius(capture_button, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(capture_button, lv_color_white(), LV_STATE_DEFAULT);
        lv_obj_set_style_bg_color(capture_button, lv_color_hex(0xCCCCCC), LV_STATE_PRESSED);
        lv_obj_set_style_bg_color(capture_button, lv_color_hex(0x777777), LV_STATE_DISABLED);
        lv_obj_set_style_border_color(capture_button, lv_color_hex(0x303030), 0);
        lv_obj_set_style_border_width(capture_button, 3, 0);
        lv_obj_set_style_shadow_width(capture_button, 0, 0);
        lv_obj_align(capture_button, LV_ALIGN_RIGHT_MID, -12, 0);
        lv_obj_add_event_cb(capture_button, capture_clicked, LV_EVENT_CLICKED, NULL);
        lv_obj_add_state(capture_button, LV_STATE_DISABLED);
    }
    lv_obj_t *cancel = button(body, LV_SYMBOL_CLOSE " Cancel", APP_EVENT_CANCEL);
    lv_obj_set_size(cancel, 100, 42);
    lv_obj_align(cancel, LV_ALIGN_TOP_LEFT, 8, 8);
    bool recovery = app_controller_session()->state == APP_STATE_RECOVERY_SCAN;
    lv_obj_t *manual = button(body, "Manual entry",
                              recovery ? APP_EVENT_START_RECOVERY_MANUAL : APP_EVENT_START_ACCOUNT_MANUAL);
    lv_obj_set_size(manual, 126, 42);
    lv_obj_align(manual, LV_ALIGN_TOP_RIGHT, -8, 8);
    if (gray && pixels) {
        message = overlay_label(body, "Starting camera...", 340);
        metrics = overlay_label(body, "", 218);
        lv_obj_align(metrics, LV_ALIGN_TOP_MID, -13, 8);
        lv_obj_align(message, LV_ALIGN_BOTTOM_MID, 0, -8);
        create_image_controls(body);
    } else {
        message = overlay_label(body, "Preview memory unavailable. Use manual entry.", 340);
        lv_obj_center(message);
    }
}

void scan_ui_update(void)
{
    if (!canvas || !gray || !pixels) return;
    const app_session_t *session = app_controller_session();
    if (!scanning(session)) return;
    uint64_t now = (uint64_t)esp_timer_get_time() / 1000;
    if (now < next_update) return;
    next_update = now + 100;
    scanner_preview_t info;
    if (!scanner_preview_copy(session->epoch, sequence, gray, &info)) return;
    sequence = info.sequence;
    if (!controls_loaded) {
        show_controls(info.controls);
        controls_loaded = true;
        lv_obj_clear_state(tune_button, LV_STATE_DISABLED);
    }
    size_t width = info.qvga ? SCANNER_QVGA_PREVIEW_WIDTH : SCANNER_PREVIEW_WIDTH;
    size_t length = width * SCANNER_PREVIEW_HEIGHT;
    for (size_t i = 0; i < length; i++)
        pixels[i] = lv_color_make(gray[i], gray[i], gray[i]);
    vault_crypto_clear(gray, length);
    lv_img_cache_invalidate_src(lv_canvas_get_img(canvas));
    lv_obj_invalidate(canvas);
    const char *text = NULL;
    switch (info.status) {
    case SCANNER_ANALYZING: text = "Analyzing captured QR..."; break;
    case SCANNER_NO_QR: text = "No QR found. Aim and capture again."; break;
    case SCANNER_UNREADABLE_QR: text = "QR unreadable. Fit the whole code in view and retry."; break;
    case SCANNER_INVALID_QR:
        text = session->state == APP_STATE_RECOVERY_SCAN ?
            "Invalid recovery QR. Try again." : "Invalid TOTP setup QR. Try again.";
        break;
    case SCANNER_MULTIPLE_QR: text = "Show only one QR and retry."; break;
    default: break;
    }
    if (info.controls_error && info.status != SCANNER_ANALYZING) text = "Camera adjustment failed. Try Reset.";
    if (info.status == SCANNER_ANALYZING || info.status == SCANNER_STARTING)
        lv_obj_add_state(capture_button, LV_STATE_DISABLED);
    else
        lv_obj_clear_state(capture_button, LV_STATE_DISABLED);
    if (text) {
        lv_label_set_text(message, text);
        lv_obj_clear_flag(message, LV_OBJ_FLAG_HIDDEN);
    } else lv_obj_add_flag(message, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text_fmt(metrics, "%u.%u fps · Decode %u ms",
        info.preview_fps_x10 / 10, info.preview_fps_x10 % 10, info.decode_ms);
}
