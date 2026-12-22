#include "collection_ui.h"
#include "account_ui.h"
#include "board_status.h"
#include "collection.h"
#include "storage.h"
#include "esp_timer.h"
#include "src/extra/libs/qrcode/qrcodegen.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum { QR_VERSION = 7, QR_SCALE = 4, QR_QUIET = 4, QR_PIXELS = (45 + 2 * QR_QUIET) * QR_SCALE };
static lv_obj_t *screen, *diagnostics_screen, *mask, *submit, *status, *acknowledge, *name_input, *qr_canvas;
static app_state_t drawn_state = APP_STATE_BOOT;
static bool drawn_pending, redraw, editing_name;
static collection_result_t drawn_result;
static uint8_t pin[VAULT_PIN_BYTES], first_pin[VAULT_PIN_BYTES];
static unsigned pin_count;
static char setup_name[TOTP_FIELD_MAX + 1] = "Personal";
static char recovery_text[COLLECTION_GROUPED_CHARS + 1];
static int64_t sampled_utc = -1;
static uint64_t next_clock_sample;
static uint8_t qr_pixels[LV_CANVAS_BUF_SIZE_INDEXED_1BIT(QR_PIXELS, QR_PIXELS)];

static void dispatch(app_event_kind_t kind)
{
    app_controller_dispatch((app_event_t){.kind = kind}, NULL);
    redraw = true;
}

static lv_obj_t *label(lv_obj_t *parent, const char *text)
{
    lv_obj_t *object = lv_label_create(parent);
    lv_obj_set_width(object, LV_PCT(100));
    lv_label_set_long_mode(object, LV_LABEL_LONG_WRAP);
    lv_label_set_text(object, text);
    return object;
}

static lv_obj_t *button(lv_obj_t *parent, const char *text, lv_event_cb_t cb, void *data)
{
    lv_obj_t *object = lv_btn_create(parent);
    lv_obj_set_size(object, LV_PCT(100), 44);
    lv_obj_set_style_bg_color(object, lv_color_hex(0x252B32), 0);
    lv_obj_set_style_radius(object, 7, 0);
    lv_obj_t *caption = lv_label_create(object);
    lv_label_set_text(caption, text);
    lv_obj_center(caption);
    lv_obj_add_event_cb(object, cb, LV_EVENT_CLICKED, data);
    return object;
}

static void enabled(lv_obj_t *object, bool value)
{
    if (value) lv_obj_clear_state(object, LV_STATE_DISABLED);
    else lv_obj_add_state(object, LV_STATE_DISABLED);
}

static void clear_pin(void)
{
    vault_crypto_clear(pin, sizeof(pin));
    pin_count = 0;
}

static void clear_recovery(void)
{
    vault_crypto_clear(recovery_text, sizeof(recovery_text));
    vault_crypto_clear(qr_pixels, sizeof(qr_pixels));
    if (qr_canvas) lv_obj_invalidate(qr_canvas);
}

static void clear_name_input(void)
{
    if (!name_input) return;
    // The textarea's label owns its mutable text allocation.
    char *text = (char *)lv_textarea_get_text(name_input);
    if (text) vault_crypto_clear(text, strlen(text));
    lv_textarea_set_text(name_input, "");
}

void collection_ui_clear(app_effects_t effects)
{
    account_ui_clear(effects);
    if (effects & (APP_EFFECT_CLEAR_INPUT | APP_EFFECT_CLEAR_SESSION)) {
        clear_pin();
        vault_crypto_clear(first_pin, sizeof(first_pin));
    }
    if (effects & APP_EFFECT_CLEAR_SESSION) {
        clear_recovery();
        clear_name_input();
        vault_crypto_clear(setup_name, sizeof(setup_name));
        memcpy(setup_name, "Personal", sizeof("Personal"));
        editing_name = false;
        redraw = true;
    }
}

static void diagnostic_clicked(lv_event_t *event)
{
    (void)event;
    if (app_controller_session()->state == APP_STATE_SAVING) return;
    dispatch(APP_EVENT_LOCK);
    lv_scr_load(diagnostics_screen);
}

static void event_clicked(lv_event_t *event)
{
    dispatch((app_event_kind_t)(uintptr_t)lv_event_get_user_data(event));
}

static void retry_mount_clicked(lv_event_t *event)
{
    (void)event;
    storage_sd_retry_mount();
    redraw = true;
}

static void pin_mask(void)
{
    char text[18];
    size_t offset = 0;
    for (unsigned i = 0; i < VAULT_PIN_BYTES; i++) {
        if (i) text[offset++] = ' ';
        text[offset++] = i < pin_count ? '*' : '_';
    }
    text[offset] = 0;
    lv_label_set_text(mask, text);
    enabled(submit, pin_count == VAULT_PIN_BYTES && !collection_read_pending());
}

static void digit_clicked(lv_event_t *event)
{
    unsigned digit = (unsigned)(uintptr_t)lv_event_get_user_data(event);
    if (collection_read_pending()) return;
    if (digit == 10) {
        if (pin_count) pin[--pin_count] = 0;
    } else if (digit < 10 && pin_count < VAULT_PIN_BYTES) {
        pin[pin_count++] = (uint8_t)('0' + digit);
    }
    pin_mask();
}

static const char *result_text(void)
{
    switch (collection_last_result()) {
    case COLLECTION_RESULT_BUSY: return "Storage or crypto worker busy. Try again.";
    case COLLECTION_RESULT_ROOT: return "Cryptographic device key unavailable.";
    case COLLECTION_RESULT_FULL: return "MicroSD full.";
    case COLLECTION_RESULT_READ_ONLY: return "MicroSD is read-only.";
    case COLLECTION_RESULT_CAPACITY: return "Collection or memory capacity reached.";
    case COLLECTION_RESULT_INVALID_ACCOUNT: return "Account data could not be saved.";
    case COLLECTION_RESULT_STORAGE: return "Storage operation failed.";
    case COLLECTION_RESULT_WRONG_PIN: return "PIN or vault authentication failed.";
    case COLLECTION_RESULT_CORRUPT: return "Vault is malformed.";
    default: return "";
    }
}

static void submit_pin(lv_event_t *event)
{
    (void)event;
    if (pin_count != VAULT_PIN_BYTES) return;
    app_state_t state = app_controller_session()->state;
    if (state == APP_STATE_CREATE_PIN) {
        memcpy(first_pin, pin, sizeof(first_pin));
        clear_pin();
        dispatch(APP_EVENT_PIN_ENTERED);
    } else if (state == APP_STATE_CONFIRM_PIN) {
        if (memcmp(first_pin, pin, sizeof(pin))) {
            clear_pin();
            vault_crypto_clear(first_pin, sizeof(first_pin));
            dispatch(APP_EVENT_PIN_MISMATCH);
        } else if (collection_prepare(pin, setup_name)) {
            clear_pin();
            vault_crypto_clear(first_pin, sizeof(first_pin));
            redraw = true;
        } else lv_label_set_text(status, result_text());
    } else if (collection_login(pin)) {
        clear_pin();
        redraw = true;
    } else {
        lv_label_set_text(status, result_text());
    }
}

static void keypad(const char *action)
{
    mask = label(screen, "");
    lv_obj_set_style_text_align(mask, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *keys = lv_obj_create(screen);
    lv_obj_set_size(keys, LV_PCT(100), 204);
    lv_obj_set_style_pad_all(keys, 0, 0);
    lv_obj_set_style_pad_row(keys, 4, 0);
    lv_obj_set_style_pad_column(keys, 4, 0);
    lv_obj_set_style_bg_opa(keys, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(keys, 0, 0);
    lv_obj_clear_flag(keys, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(keys, LV_FLEX_FLOW_ROW_WRAP);
    for (unsigned i = 1; i <= 9; i++) {
        char digit[2] = {(char)('0' + i), 0};
        lv_obj_t *key = button(keys, digit, digit_clicked, (void *)(uintptr_t)i);
        lv_obj_set_size(key, LV_PCT(31), 46);
    }
    lv_obj_t *zero = button(keys, "0", digit_clicked, NULL);
    lv_obj_set_size(zero, LV_PCT(31), 46);
    lv_obj_t *erase = button(keys, "Delete", digit_clicked, (void *)(uintptr_t)10);
    lv_obj_set_size(erase, LV_PCT(64), 46);
    submit = button(screen, action, submit_pin, NULL);
    status = label(screen, result_text());
    pin_mask();
}

static void name_clicked(lv_event_t *event)
{
    (void)event;
    editing_name = true;
    redraw = true;
}

static void name_done(lv_event_t *event)
{
    (void)event;
    const char *text = lv_textarea_get_text(name_input);
    size_t length = strlen(text);
    if (!length) {
        text = "Personal";
        length = strlen(text);
    }
    if (totp_validate_field((totp_text_t){text, length}, true) != TOTP_OK) {
        lv_label_set_text(status, "Use a valid name, up to 96 UTF-8 bytes.");
        return;
    }
    vault_crypto_clear(setup_name, sizeof(setup_name));
    memcpy(setup_name, text, length);
    clear_name_input();
    editing_name = false;
    redraw = true;
}

static void new_collection(void)
{
    if (editing_name) {
        label(screen, "Collection name");
        name_input = lv_textarea_create(screen);
        lv_obj_set_width(name_input, LV_PCT(100));
        lv_textarea_set_one_line(name_input, true);
        lv_textarea_set_max_length(name_input, TOTP_FIELD_MAX);
        lv_textarea_set_text(name_input, setup_name);
        lv_obj_t *keyboard = lv_keyboard_create(screen);
        lv_obj_set_size(keyboard, LV_PCT(100), 180);
        lv_keyboard_set_textarea(keyboard, name_input);
        button(screen, "Save name", name_done, NULL);
        status = label(screen, "");
        return;
    }
    label(screen, "New collection");
    label(screen, "Create an encrypted collection on this blank MicroSD card.");
    lv_obj_t *name = label(screen, "");
    lv_label_set_text_fmt(name, "Name: %s", setup_name);
    button(screen, "Change name", name_clicked, NULL);
    storage_sd_snapshot_t card = storage_sd_snapshot();
    lv_obj_t *create = button(screen, "Create collection", event_clicked, (void *)(uintptr_t)APP_EVENT_START_SETUP);
    enabled(create, collection_root_available() && collection_retry_available() && !card.read_only && card.free_bytes > 0);
    label(screen, result_text());
}

static bool draw_recovery_qr(const char *uri)
{
    uint8_t input[qrcodegen_BUFFER_LEN_FOR_VERSION(QR_VERSION)] = {0};
    uint8_t code[qrcodegen_BUFFER_LEN_FOR_VERSION(QR_VERSION)] = {0};
    size_t length = strlen(uri);
    bool ok = length <= sizeof(input);
    if (ok) {
        memcpy(input, uri, length);
        ok = qrcodegen_encodeBinary(input, length, code, qrcodegen_Ecc_MEDIUM,
                                    QR_VERSION, QR_VERSION, qrcodegen_Mask_AUTO, true);
    }
    vault_crypto_clear(input, sizeof(input));
    if (!ok) {
        vault_crypto_clear(code, sizeof(code));
        return false;
    }
    memset(qr_pixels, 0, sizeof(qr_pixels));
    const unsigned stride = (QR_PIXELS + 7) / 8;
    int size = qrcodegen_getSize(code);
    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            if (!qrcodegen_getModule(code, x, y)) continue;
            for (unsigned dy = 0; dy < QR_SCALE; dy++) {
                unsigned py = ((unsigned)y + QR_QUIET) * QR_SCALE + dy;
                for (unsigned dx = 0; dx < QR_SCALE; dx++) {
                    unsigned px = ((unsigned)x + QR_QUIET) * QR_SCALE + dx;
                    qr_pixels[8 + py * stride + px / 8] |= 1u << (7 - px % 8);
                }
            }
        }
    }
    vault_crypto_clear(code, sizeof(code));
    qr_canvas = lv_canvas_create(screen);
    lv_canvas_set_buffer(qr_canvas, qr_pixels, QR_PIXELS, QR_PIXELS, LV_IMG_CF_INDEXED_1BIT);
    lv_canvas_set_palette(qr_canvas, 0, lv_color_white());
    lv_canvas_set_palette(qr_canvas, 1, lv_color_black());
    return true;
}

static void acknowledge_changed(lv_event_t *event)
{
    enabled(submit, lv_obj_has_state(lv_event_get_target(event), LV_STATE_CHECKED));
}

static void finish_clicked(lv_event_t *event)
{
    (void)event;
    if (!lv_obj_has_state(acknowledge, LV_STATE_CHECKED)) return;
    if (collection_acknowledge()) {
        clear_recovery();
        redraw = true;
    } else lv_label_set_text(status, result_text());
}

static void recovery_screen(void)
{
    label(screen, "Save your recovery key");
    label(screen, "Keep it offline. It will be shown once.");
    char uri[COLLECTION_RECOVERY_URI_MAX] = {0};
    bool ok = collection_recovery_text(recovery_text, uri) && draw_recovery_qr(uri);
    vault_crypto_clear(uri, sizeof(uri));
    if (!ok) {
        clear_recovery();
        label(screen, "Recovery QR could not be generated. Cancel setup.");
        button(screen, "Cancel", event_clicked, (void *)(uintptr_t)APP_EVENT_CANCEL);
        return;
    }
    lv_obj_t *key = label(screen, "");
    lv_label_set_text_static(key, recovery_text);
    acknowledge = lv_checkbox_create(screen);
    lv_checkbox_set_text(acknowledge, "I saved the recovery key");
    lv_obj_add_event_cb(acknowledge, acknowledge_changed, LV_EVENT_VALUE_CHANGED, NULL);
    submit = button(screen, "Finish setup", finish_clicked, NULL);
    enabled(submit, false);
    status = label(screen, "");
    button(screen, "Cancel setup", event_clicked, (void *)(uintptr_t)APP_EVENT_CANCEL);
}

static void render(void)
{
    app_state_t state = app_controller_session()->state;
    clear_name_input();
    clear_recovery();
    account_ui_before_render();
    lv_obj_clean(screen);
    mask = submit = status = acknowledge = name_input = qr_canvas = NULL;
    lv_obj_scroll_to_y(screen, 0, LV_ANIM_OFF);
    label(screen, "Authenticator");
    if (collection_test_mode()) label(screen, "TEST ROOT - disposable cards only");
    else if (!collection_root_available()) label(screen, "Protected device key unavailable");
    if (!collection_retry_available()) label(screen, "Retry storage unavailable");
    switch (state) {
    case APP_STATE_NO_CARD:
    case APP_STATE_BOOT:
        label(screen, "Insert a FAT32 MicroSD card.");
        break;
    case APP_STATE_MOUNTING:
        label(screen, "Checking MicroSD...");
        break;
    case APP_STATE_NEW_COLLECTION:
        new_collection();
        break;
    case APP_STATE_CREATE_PIN:
        label(screen, "Create a six-digit PIN");
        keypad("Next");
        button(screen, "Cancel", event_clicked, (void *)(uintptr_t)APP_EVENT_CANCEL);
        break;
    case APP_STATE_CONFIRM_PIN:
        label(screen, "Confirm your PIN");
        keypad("Confirm PIN");
        button(screen, "Cancel", event_clicked, (void *)(uintptr_t)APP_EVENT_CANCEL);
        break;
    case APP_STATE_PIN_MISMATCH:
        label(screen, "PINs do not match.");
        button(screen, "Try again", event_clicked, (void *)(uintptr_t)APP_EVENT_RETRY_PIN);
        button(screen, "Cancel", event_clicked, (void *)(uintptr_t)APP_EVENT_CANCEL);
        break;
    case APP_STATE_PREPARING_COLLECTION:
        label(screen, "Preparing encrypted collection...");
        button(screen, "Cancel", event_clicked, (void *)(uintptr_t)APP_EVENT_CANCEL);
        break;
    case APP_STATE_SHOW_RECOVERY_ONCE:
        recovery_screen();
        break;
    case APP_STATE_LOCKED:
    case APP_STATE_WRONG_PIN:
        if (collection_read_pending()) {
            label(screen, "Reading collection...");
            button(screen, "Cancel", event_clicked, (void *)(uintptr_t)APP_EVENT_LOCK);
        } else {
            label(screen, "Unlock collection");
            if (state == APP_STATE_WRONG_PIN) label(screen, "PIN or vault authentication failed.");
            if (collection_root_available() && collection_retry_available()) keypad("Unlock");
        }
        break;
    case APP_STATE_RETRY_DELAY:
        label(screen, "Too many attempts");
        status = label(screen, "");
        break;
    case APP_STATE_UNLOCKING:
        label(screen, "Verifying PIN...");
        button(screen, "Cancel", event_clicked, (void *)(uintptr_t)APP_EVENT_CANCEL);
        break;
    case APP_STATE_SAVING:
        label(screen, "Saving and verifying collection...");
        break;
    case APP_STATE_UNLOCKED:
    case APP_STATE_CLOCK_INVALID:
    case APP_STATE_SCAN_ACCOUNT:
    case APP_STATE_MANUAL_ACCOUNT:
    case APP_STATE_EDIT_ACCOUNT:
    case APP_STATE_CONFIRM_ACCOUNT:
    case APP_STATE_CONFIRM_DELETE:
        account_ui_render(screen, state);
        break;
    case APP_STATE_RECOVERY_REQUIRED:
        label(screen, "This device is not registered for the collection. Recovery key required.");
        break;
    case APP_STATE_CORRUPT_VAULT:
        label(screen, "Vault needs recovery or inspection. Existing files are preserved.");
        break;
    case APP_STATE_STORAGE_ERROR:
        label(screen, "Storage error");
        label(screen, result_text());
        button(screen, "Check card again", retry_mount_clicked, NULL);
        break;
    default:
        label(screen, "Collection detected. Reinsert the card to check its device slot.");
        break;
    }
    if (state != APP_STATE_SAVING && state != APP_STATE_SHOW_RECOVERY_ONCE)
        button(screen, "Diagnostics", diagnostic_clicked, NULL);
    drawn_state = state;
    drawn_pending = collection_read_pending();
    drawn_result = collection_last_result();
    redraw = false;
}

void collection_ui_init(lv_obj_t *diagnostics)
{
    diagnostics_screen = diagnostics;
    screen = lv_obj_create(NULL);
    lv_obj_set_flex_flow(screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(screen, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x101216), 0);
    lv_obj_set_style_text_color(screen, lv_color_hex(0xF2F4F6), 0);
    lv_obj_set_style_pad_all(screen, 12, 0);
    lv_obj_set_style_pad_row(screen, 8, 0);
    collection_ui_show();
}

void collection_ui_show(void)
{
    if (!screen) return;
    redraw = true;
    next_clock_sample = 0;
    sampled_utc = -1;
    lv_scr_load(screen);
    collection_ui_update();
}

void collection_ui_redraw(void)
{
    redraw = true;
}

static bool sample_clock(void)
{
    uint64_t now = (uint64_t)esp_timer_get_time() / 1000;
    if (now < next_clock_sample) return false;
    next_clock_sample = now + 250;
    time_t utc;
    bool valid = board_rtc_read(&utc) == BOARD_RTC_RUNNING;
    sampled_utc = valid ? (int64_t)utc : -1;
    if (valid != app_controller_session()->clock_trusted)
        app_controller_dispatch((app_event_t){.kind = valid ? APP_EVENT_CLOCK_VALID : APP_EVENT_CLOCK_INVALID}, NULL);
    return true;
}

void collection_ui_update(void)
{
    if (!screen || lv_scr_act() != screen) return;
    bool sampled = sample_clock();
    const app_session_t *session = app_controller_session();
    bool render_needed = redraw || drawn_state != session->state || drawn_pending != collection_read_pending();
    if (render_needed) render();
    if (drawn_result != collection_last_result()) {
        drawn_result = collection_last_result();
        if (status && (session->state == APP_STATE_CONFIRM_PIN || session->state == APP_STATE_LOCKED ||
            session->state == APP_STATE_WRONG_PIN || session->state == APP_STATE_SHOW_RECOVERY_ONCE))
            lv_label_set_text(status, result_text());
    }
    if (sampled || render_needed) account_ui_update(sampled_utc);
    account_ui_scan_update();
    if (session->state == APP_STATE_RETRY_DELAY && status) {
        uint64_t now = (uint64_t)esp_timer_get_time() / 1000;
        uint64_t elapsed = now >= session->retry_since_ms ? now - session->retry_since_ms : 0;
        unsigned seconds = elapsed < session->retry_delay_ms ?
            (unsigned)((session->retry_delay_ms - elapsed + 999) / 1000) : 0;
        char text[48];
        snprintf(text, sizeof(text), "Try again in %u seconds", seconds);
        if (strcmp(lv_label_get_text(status), text)) lv_label_set_text(status, text);
    }
}
