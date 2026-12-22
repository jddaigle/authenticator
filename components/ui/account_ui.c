#include "account_ui.h"
#include "scan_ui.h"
#include "landscape_layout.h"
#include "collection_ui.h"
#include "collection.h"
#include "vault.h"
#include "keyboard.h"
#include "board_status.h"
#include "esp_timer.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

enum {
    ACCOUNT_COLUMNS = 2,
    ACCOUNT_CARD_WIDTH = 225,
    ACCOUNT_CARD_HEIGHT = 96,
    ACCOUNT_GAP = 6,
    ACCOUNT_ROW_HEIGHT = ACCOUNT_CARD_HEIGHT + ACCOUNT_GAP,
    VISIBLE_CARDS = 8,
    SECRET_CHARS = (TOTP_SECRET_MAX * 8 + 4) / 5,
};

_Static_assert(((VAULT_MAX_ACCOUNTS + ACCOUNT_COLUMNS - 1) / ACCOUNT_COLUMNS) * ACCOUNT_ROW_HEIGHT < LV_COORD_MAX,
               "Enable large LVGL coordinates for the full account list");

typedef struct {
    size_t index;
    collection_account_view_t view;
    char code[TOTP_CODE_MAX + 1];
    char countdown[24];
    lv_obj_t *card;
    lv_obj_t *issuer_label;
    lv_obj_t *account_label;
    lv_obj_t *code_label;
    lv_obj_t *count_label;
    totp_cache_t cache;
} account_row_t;

typedef struct {
    size_t index;
    collection_account_view_t fields;
    char secret[SECRET_CHARS + 1];
    size_t secret_length;
    bool replace_secret;
    bool secret_page;
} account_form_t;

static account_form_t form;
static account_row_t rows[VISIBLE_CARDS];
static unsigned row_count;
static lv_obj_t *account_scroll, *account_cards;
static lv_coord_t scroll_position;
static int64_t displayed_utc = -1;
static bool edit_mode;
static size_t selected_account = SIZE_MAX;
static totp_cache_t detail_cache;
static char detail_code[TOTP_CODE_MAX + 1];
static lv_obj_t *detail_code_label, *detail_countdown, *detail_type;
static bool scan_qvga;
static char name[TOTP_FIELD_MAX + 1];
static collection_account_view_t confirmation;
static lv_obj_t *parent_screen, *issuer_input, *account_input, *period_input, *keyboard;
static lv_obj_t *algorithm_input, *digits_input, *status, *secret_count;

// Small monochrome toolbar icons using LVGL's alpha-only image format.
static const uint8_t lock_icon_bits[] = {
    0x07, 0xe0, 0x0c, 0x30, 0x18, 0x18, 0x18, 0x18,
    0x18, 0x18, 0x18, 0x18, 0x3f, 0xfc, 0x3f, 0xfc,
    0x3e, 0x7c, 0x3e, 0x7c, 0x3f, 0x7c, 0x3f, 0x7c,
    0x3f, 0xfc, 0x3f, 0xfc, 0x1f, 0xf8, 0x00, 0x00,
};
static const uint8_t qr_icon_bits[] = {
    0xfe, 0x7f, 0x82, 0x41, 0xba, 0x5d, 0xba, 0x5d,
    0xba, 0x5d, 0x82, 0x41, 0xfe, 0x7f, 0x00, 0x00,
    0x00, 0x00, 0xfe, 0x65, 0x82, 0x4c, 0xba, 0x11,
    0xba, 0x6a, 0xba, 0x2b, 0x82, 0x44, 0xfe, 0x6b,
};
static const lv_img_dsc_t lock_icon = {
    .header = {.cf = LV_IMG_CF_ALPHA_1BIT, .w = 16, .h = 16},
    .data_size = sizeof(lock_icon_bits), .data = lock_icon_bits,
};
static const lv_img_dsc_t qr_icon = {
    .header = {.cf = LV_IMG_CF_ALPHA_1BIT, .w = 16, .h = 16},
    .data_size = sizeof(qr_icon_bits), .data = qr_icon_bits,
};

static void button_icon(lv_obj_t *button, const lv_img_dsc_t *source, lv_color_t color)
{
    lv_obj_t *caption = lv_obj_get_child(button, 0);
    lv_obj_align(caption, LV_ALIGN_CENTER, 10, 0);
    lv_obj_t *icon = lv_img_create(button);
    lv_img_set_src(icon, source);
    lv_obj_set_style_img_recolor(icon, color, 0);
    lv_obj_set_style_img_recolor_opa(icon, LV_OPA_COVER, 0);
    lv_obj_align_to(icon, caption, LV_ALIGN_OUT_LEFT_MID, -5, 0);
    lv_obj_clear_flag(icon, LV_OBJ_FLAG_CLICKABLE);
}

static lv_obj_t *label(lv_obj_t *parent, const char *text, bool use_static)
{
    lv_obj_t *object = lv_label_create(parent);
    lv_obj_set_width(object, LV_PCT(100));
    lv_label_set_long_mode(object, LV_LABEL_LONG_WRAP);
    if (use_static) lv_label_set_text_static(object, text);
    else lv_label_set_text(object, text);
    return object;
}

LV_FONT_DECLARE(account_name_font);

static void style_issuer(lv_obj_t *object)
{
    lv_obj_set_style_text_font(object, &account_name_font, 0);
    lv_obj_set_style_text_color(object, lv_color_hex(0xB5F52B), 0);
}


static void dispatch(app_event_kind_t kind)
{
    app_controller_dispatch((app_event_t){.kind = kind}, NULL);
    collection_ui_redraw();
}

static void event_clicked(lv_event_t *event)
{
    dispatch((app_event_kind_t)(uintptr_t)lv_event_get_user_data(event));
}

static void wipe_textarea(lv_obj_t *object)
{
    if (!object) return;
    // The textarea owns a mutable dynamic label string.
    char *text = (char *)lv_textarea_get_text(object);
    if (text) vault_crypto_clear(text, strlen(text));
    lv_textarea_set_text(object, "");
}

static void clear_display(void)
{
    keyboard_cancel();
    totp_cache_clear(&detail_cache);
    vault_crypto_clear(detail_code, sizeof(detail_code));
    if (detail_code_label) lv_obj_invalidate(detail_code_label);
    for (unsigned i = 0; i < row_count; i++) {
        totp_cache_clear(&rows[i].cache);
        vault_crypto_clear(&rows[i].view, sizeof(rows[i].view));
        vault_crypto_clear(rows[i].code, sizeof(rows[i].code));
        vault_crypto_clear(rows[i].countdown, sizeof(rows[i].countdown));
        if (rows[i].code_label) lv_obj_invalidate(rows[i].code_label);
        if (rows[i].count_label) lv_obj_invalidate(rows[i].count_label);
    }
    vault_crypto_clear(name, sizeof(name));
    vault_crypto_clear(&confirmation, sizeof(confirmation));
    if (parent_screen) lv_obj_invalidate(parent_screen);
}

void account_ui_before_render(void)
{
    scan_ui_before_render();
    clear_display();
    wipe_textarea(issuer_input);
    wipe_textarea(account_input);
    wipe_textarea(period_input);
    vault_crypto_clear(rows, sizeof(rows));
    row_count = 0;
    account_scroll = account_cards = NULL;
    displayed_utc = -1;
    detail_code_label = detail_countdown = detail_type = NULL;
    issuer_input = account_input = period_input = keyboard = NULL;
    algorithm_input = digits_input = status = secret_count = NULL;
    parent_screen = NULL;
}

void account_ui_clear(app_effects_t effects)
{
    if (effects & (APP_EFFECT_CLEAR_INPUT | APP_EFFECT_CLEAR_SESSION)) {
        selected_account = SIZE_MAX;
        scan_ui_clear();
        vault_crypto_clear(&form, sizeof(form));
        form.index = SIZE_MAX;
        form.fields.algorithm = TOTP_SHA1;
        form.fields.digits = 6;
        form.fields.period = 30;
        form.replace_secret = true;
        wipe_textarea(issuer_input);
        wipe_textarea(account_input);
        wipe_textarea(period_input);
    }
    if (effects & APP_EFFECT_CLEAR_SESSION) {
        scroll_position = 0;
        displayed_utc = -1;
        edit_mode = false;
        clear_display();
    }
}

static const char *error_text(void)
{
    switch (collection_last_result()) {
    case COLLECTION_RESULT_DUPLICATE: return "Account already exists.";
    case COLLECTION_RESULT_INVALID_ACCOUNT: return "Check the account name, Base32 secret and period.";
    case COLLECTION_RESULT_CAPACITY: return "Collection or memory capacity reached.";
    case COLLECTION_RESULT_BUSY: return "Worker busy. Try again.";
    case COLLECTION_RESULT_CAMERA: return "Camera unavailable. Enter the account manually or try QVGA.";
    case COLLECTION_RESULT_FULL: return "MicroSD full.";
    case COLLECTION_RESULT_READ_ONLY: return "MicroSD is read-only.";
    case COLLECTION_RESULT_ROOT: return "Random source unavailable.";
    default: return "Account operation failed.";
    }
}

static void scan_clicked(lv_event_t *event)
{
    bool qvga = (uintptr_t)lv_event_get_user_data(event) != 0;
    app_epoch_t before = app_controller_session()->epoch;
    if (collection_scan_start(qvga)) {
        scan_qvga = qvga;
        form.index = SIZE_MAX;
        form.replace_secret = true;
        collection_ui_redraw();
    } else {
        if (status) {
            lv_label_set_text(status, error_text());
            lv_obj_scroll_to_view(status, LV_ANIM_OFF);
        }
        if (!app_epoch_equal(before, app_controller_session()->epoch)) collection_ui_redraw();
    }
}

static void account_card_clicked(lv_event_t *event)
{
    account_row_t *row = lv_event_get_user_data(event);
    if (row->index == SIZE_MAX) return;
    if (edit_mode) {
        vault_crypto_clear(&form, sizeof(form));
        if (!collection_account_view(row->index, &form.fields)) return;
        form.index = row->index;
        dispatch(APP_EVENT_OPEN_ACCOUNT_EDIT);
        return;
    }
    selected_account = row->index;
    collection_ui_redraw();
}

static void type_code_clicked(lv_event_t *event)
{
    (void)event;
    if (selected_account == SIZE_MAX || edit_mode) return;
    time_t utc;
    if (board_rtc_read(&utc) != BOARD_RTC_RUNNING) {
        keyboard_cancel();
        account_ui_update(-1);
        lv_label_set_text(status, "UTC unavailable. Set UTC in Settings.");
        return;
    }
    totp_display_t display;
    if (collection_account_code(selected_account, utc, &detail_cache, &display) != TOTP_OK) return;
    account_ui_update(utc);
    if (display.seconds_left <= 1) {
        lv_label_set_text(status, "Code changing. Tap again.");
    } else if (!keyboard_connected()) {
        lv_label_set_text(status, "USB keyboard disconnected.");
    } else if (keyboard_busy()) {
        lv_label_set_text(status, "Keyboard busy. Tap again.");
    } else {
        // Leave one whole second of margin for the RTC's second resolution.
        uint64_t deadline = (uint64_t)esp_timer_get_time() / 1000 +
            (uint64_t)(display.seconds_left - 1) * 1000;
        if (keyboard_type_code(display.code, deadline)) lv_label_set_text(status, "");
        else lv_label_set_text(status, "Keyboard unavailable.");
    }
    totp_display_clear(&display);
}

static void close_code_clicked(lv_event_t *event)
{
    (void)event;
    selected_account = SIZE_MAX;
    keyboard_cancel();
    collection_ui_redraw();
}

static void account_code_view(void)
{
    if (confirmation.issuer[0]) {
        lv_obj_t *issuer = label(parent_screen, confirmation.issuer, true);
        style_issuer(issuer);
        lv_obj_set_style_text_align(issuer, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_max_height(issuer, 36, 0);
    }
    lv_obj_t *account = label(parent_screen, confirmation.account, true);
    lv_obj_set_style_text_align(account, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_max_height(account, 36, 0);
    lv_obj_t *code_area = ui_flow(parent_screen, LV_FLEX_FLOW_COLUMN, LV_PCT(100), 0, 8);
    lv_obj_set_flex_grow(code_area, 1);
    lv_obj_set_flex_align(code_area, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    detail_code_label = label(code_area, detail_code, true);
    lv_obj_set_style_text_align(detail_code_label, LV_TEXT_ALIGN_CENTER, 0);
#if LV_FONT_MONTSERRAT_32
    lv_obj_set_style_text_font(detail_code_label, &lv_font_montserrat_32, 0);
#elif LV_FONT_MONTSERRAT_20
    lv_obj_set_style_text_font(detail_code_label, &lv_font_montserrat_20, 0);
#endif
    detail_countdown = label(code_area, "", false);
    lv_obj_set_style_text_align(detail_countdown, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(detail_countdown, lv_color_hex(0xB5F52B), 0);
    status = label(code_area, "", false);
    lv_obj_set_style_text_align(status, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *actions = ui_flow(parent_screen, LV_FLEX_FLOW_ROW, LV_PCT(100), 52, 8);
    detail_type = ui_button(actions, LV_SYMBOL_KEYBOARD " Type", type_code_clicked, NULL);
    lv_obj_set_size(detail_type, LV_PCT(49), 52);
    ui_primary(detail_type);
    lv_obj_add_state(detail_type, LV_STATE_DISABLED);
    lv_obj_t *close = ui_button(actions, "Close", close_code_clicked, NULL);
    lv_obj_set_size(close, LV_PCT(49), 52);
}

static void edit_mode_clicked(lv_event_t *event)
{
    (void)event;
    edit_mode = !edit_mode;
    selected_account = SIZE_MAX;
    keyboard_cancel();
    collection_ui_redraw();
}

static void update_visible_accounts(void)
{
    unsigned count = collection_account_count();
    lv_coord_t offset = lv_obj_get_scroll_y(account_scroll);
    scroll_position = offset > 0 ? offset : 0;
    lv_coord_t card_offset = scroll_position - lv_obj_get_y(account_cards);
    unsigned first = card_offset > 0 ? (unsigned)(card_offset / ACCOUNT_ROW_HEIGHT) * ACCOUNT_COLUMNS : 0;
    bool changed = false;
    for (unsigned i = 0; i < row_count; i++) {
        account_row_t *row = &rows[i];
        size_t index = first + i < count ? first + i : SIZE_MAX;
        if (row->index == index) continue;
        changed = true;
        totp_cache_clear(&row->cache);
        vault_crypto_clear(&row->view, sizeof(row->view));
        vault_crypto_clear(row->code, sizeof(row->code));
        vault_crypto_clear(row->countdown, sizeof(row->countdown));
        row->index = SIZE_MAX;
        if (index == SIZE_MAX || !collection_account_view(index, &row->view)) {
            lv_obj_add_flag(row->card, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        row->index = index;
        lv_obj_set_pos(row->card, (index % ACCOUNT_COLUMNS) * (ACCOUNT_CARD_WIDTH + ACCOUNT_GAP),
                       (index / ACCOUNT_COLUMNS) * ACCOUNT_ROW_HEIGHT);
        lv_label_set_text_static(row->issuer_label, row->view.issuer);
        lv_label_set_text_static(row->account_label, row->view.account);
        if (row->view.issuer[0]) lv_obj_clear_flag(row->issuer_label, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(row->issuer_label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(row->card, LV_OBJ_FLAG_HIDDEN);
    }
    if (changed) account_ui_update(displayed_utc);
}

static void account_scrolled(lv_event_t *event)
{
    if (account_scroll && lv_event_get_target(event) == account_scroll) update_visible_accounts();
}

static void account_list(lv_event_cb_t settings_clicked)
{
    unsigned count = collection_account_count();
    account_scroll = ui_flow(parent_screen, LV_FLEX_FLOW_COLUMN, LV_PCT(100), 0, 6);
    lv_obj_set_flex_grow(account_scroll, 1);
    lv_obj_add_flag(account_scroll, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(account_scroll, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(account_scroll, LV_SCROLLBAR_MODE_OFF);
    lv_obj_t *actions = ui_flow(account_scroll, LV_FLEX_FLOW_ROW, LV_PCT(100), 44, 6);
    lv_obj_t *settings = ui_button(actions, LV_SYMBOL_SETTINGS " Settings", settings_clicked, NULL);
    lv_obj_set_width(settings, 119);
    lv_obj_t *lock = ui_button(actions, "Lock", event_clicked, (void *)(uintptr_t)APP_EVENT_LOCK);
    lv_obj_set_width(lock, 85);
    button_icon(lock, &lock_icon, lv_color_hex(0xF2F4F6));
    lv_obj_t *edit = ui_button(actions, edit_mode ? LV_SYMBOL_OK " Done" : LV_SYMBOL_EDIT " Edit", edit_mode_clicked, NULL);
    lv_obj_set_width(edit, 100);
    if (edit_mode) ui_primary(edit);
    lv_obj_t *scan = ui_button(actions, "Scan QR", scan_clicked, NULL);
    lv_obj_set_width(scan, 134);
    ui_primary(scan);
    button_icon(scan, &qr_icon, lv_color_hex(0x101216));
    if (count >= VAULT_MAX_ACCOUNTS) lv_obj_add_state(scan, LV_STATE_DISABLED);
    if (collection_name(name)) label(account_scroll, name, true);
    status = label(account_scroll, "", false);
    if (!edit_mode && !keyboard_start()) lv_label_set_text(status, "USB keyboard unavailable.");
    if (!app_controller_session()->clock_trusted)
        label(account_scroll, "UTC unavailable. Set UTC in System diagnostics.", false);
    if (!count) {
        scroll_position = 0;
        label(account_scroll, "No accounts. Scan a TOTP QR to get started.", false);
        return;
    }
    lv_obj_t *cards = account_cards = lv_obj_create(account_scroll);
    lv_obj_remove_style_all(cards);
    lv_obj_set_size(cards, LV_PCT(100),
        ((count + ACCOUNT_COLUMNS - 1) / ACCOUNT_COLUMNS) * ACCOUNT_ROW_HEIGHT - ACCOUNT_GAP);
    lv_obj_clear_flag(cards, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(cards, LV_OBJ_FLAG_SCROLL_CHAIN_VER);
    for (unsigned i = 0; i < count && row_count < VISIBLE_CARDS; i++) {
        account_row_t *row = &rows[row_count];
        row->index = SIZE_MAX;
        row_count++;
        lv_obj_t *card = lv_btn_create(cards);
        row->card = card;
        lv_obj_set_size(card, ACCOUNT_CARD_WIDTH, ACCOUNT_CARD_HEIGHT);
        lv_obj_set_style_bg_color(card, lv_color_hex(0x1D2127), 0);
        lv_obj_set_style_pad_all(card, 6, 0);
        lv_obj_set_style_pad_row(card, 3, 0);
        lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
        lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLL_CHAIN_VER | LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_event_cb(card, account_card_clicked, LV_EVENT_CLICKED, row);
        row->issuer_label = label(card, row->view.issuer, true);
        style_issuer(row->issuer_label);
        lv_obj_clear_flag(row->issuer_label, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_height(row->issuer_label, 21);
        lv_label_set_long_mode(row->issuer_label, LV_LABEL_LONG_CLIP);
        row->account_label = label(card, row->view.account, true);
        lv_obj_clear_flag(row->account_label, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_height(row->account_label, 28);
        lv_obj_t *code_row = ui_flow(card, LV_FLEX_FLOW_ROW, LV_PCT(100), LV_SIZE_CONTENT, 4);
        lv_obj_clear_flag(code_row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_flex_align(code_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        row->code_label = label(code_row, row->code, true);
        lv_obj_set_width(row->code_label, LV_PCT(67));
        lv_obj_clear_flag(row->code_label, LV_OBJ_FLAG_CLICKABLE);
#if LV_FONT_MONTSERRAT_20
        lv_obj_set_style_text_font(row->code_label, &lv_font_montserrat_20, 0);
#endif
        row->count_label = label(code_row, row->countdown, true);
        lv_obj_clear_flag(row->count_label, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_width(row->count_label, LV_PCT(29));
        lv_obj_set_style_text_align(row->count_label, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_style_text_color(row->count_label, lv_color_hex(0xB5F52B), 0);
    }
    lv_obj_update_layout(parent_screen);
    lv_obj_scroll_to_y(account_scroll, scroll_position, LV_ANIM_OFF);
    update_visible_accounts();
    lv_obj_add_event_cb(account_scroll, account_scrolled, LV_EVENT_SCROLL, NULL);
}

static void keyboard_focus(lv_event_t *event)
{
    lv_obj_t *target = lv_event_get_target(event);
    lv_keyboard_set_mode(keyboard, target == period_input ? LV_KEYBOARD_MODE_NUMBER : LV_KEYBOARD_MODE_TEXT_LOWER);
    lv_keyboard_set_textarea(keyboard, target);
    lv_obj_clear_flag(keyboard, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(keyboard);
    lv_obj_scroll_to_view(target, LV_ANIM_OFF);
    lv_area_t target_area, keyboard_area;
    lv_obj_update_layout(parent_screen);
    lv_obj_get_coords(target, &target_area);
    lv_obj_get_coords(keyboard, &keyboard_area);
    if (target_area.y2 >= keyboard_area.y1)
        lv_obj_scroll_by(parent_screen, 0, keyboard_area.y1 - target_area.y2 - 12, LV_ANIM_OFF);
}

static void keyboard_done(lv_event_t *event)
{
    (void)event;
    lv_keyboard_set_textarea(keyboard, NULL);
    lv_obj_add_flag(keyboard, LV_OBJ_FLAG_HIDDEN);
}

static lv_obj_t *text_field(lv_obj_t *parent, const char *title, const char *value, unsigned max_length)
{
    label(parent, title, false);
    lv_obj_t *object = lv_textarea_create(parent);
    lv_obj_set_width(object, LV_PCT(100));
    lv_textarea_set_one_line(object, true);
    lv_textarea_set_max_length(object, max_length);
    lv_textarea_set_text(object, value);
    lv_obj_add_event_cb(object, keyboard_focus, LV_EVENT_CLICKED, NULL);
    return object;
}

static bool capture_fields(void)
{
    if (!issuer_input) return false;
    const char *issuer = lv_textarea_get_text(issuer_input);
    const char *account = lv_textarea_get_text(account_input);
    if (strlen(issuer) > TOTP_FIELD_MAX || strlen(account) > TOTP_FIELD_MAX) {
        lv_label_set_text(status, "Names must fit within 96 UTF-8 bytes.");
        return false;
    }
    vault_crypto_clear(form.fields.issuer, sizeof(form.fields.issuer));
    vault_crypto_clear(form.fields.account, sizeof(form.fields.account));
    snprintf(form.fields.issuer, sizeof(form.fields.issuer), "%s", issuer);
    snprintf(form.fields.account, sizeof(form.fields.account), "%s", account);
    form.fields.algorithm = (totp_algorithm_t)lv_dropdown_get_selected(algorithm_input);
    form.fields.digits = lv_dropdown_get_selected(digits_input) ? 8 : 6;
    form.fields.period = (unsigned)strtoul(lv_textarea_get_text(period_input), NULL, 10);
    return true;
}

static void secret_clicked(lv_event_t *event)
{
    (void)event;
    if (!capture_fields()) return;
    form.replace_secret = true;
    form.secret_page = true;
    collection_ui_redraw();
}

static void keep_secret_clicked(lv_event_t *event)
{
    (void)event;
    if (!capture_fields()) return;
    vault_crypto_clear(form.secret, sizeof(form.secret));
    form.secret_length = 0;
    form.replace_secret = false;
    collection_ui_redraw();
}

static void secret_key_clicked(lv_event_t *event)
{
    lv_obj_t *matrix = lv_event_get_target(event);
    const char *key = lv_btnmatrix_get_btn_text(matrix, lv_btnmatrix_get_selected_btn(matrix));
    if (!key) return;
    if (!strcmp(key, "Done")) {
        form.secret_page = false;
        collection_ui_redraw();
        return;
    }
    if (!strcmp(key, "Delete")) {
        if (form.secret_length) form.secret[--form.secret_length] = 0;
    } else if (key[0] && !key[1] && form.secret_length < SECRET_CHARS) {
        form.secret[form.secret_length++] = key[0];
    }
    lv_label_set_text_fmt(secret_count, "%u Base32 characters entered", (unsigned)form.secret_length);
}

static void secret_editor(void)
{
    static const char *const keys[] = {
        "A","B","C","D","E","F","G","H","\n",
        "I","J","K","L","M","N","O","P","\n",
        "Q","R","S","T","U","V","W","X","\n",
        "Y","Z","2","3","4","5","6","7","\n",
        "Delete","Done",""
    };
    label(parent_screen, "Enter Base32 secret", false);
    lv_obj_t *top = ui_flow(parent_screen, LV_FLEX_FLOW_ROW, LV_PCT(100), 44, 6);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    secret_count = label(top, "", false);
    lv_obj_set_width(secret_count, LV_PCT(64));
    lv_label_set_text_fmt(secret_count, "%u Base32 characters entered", (unsigned)form.secret_length);
    lv_obj_t *cancel = ui_button(top, "Cancel", event_clicked, (void *)(uintptr_t)APP_EVENT_CANCEL);
    lv_obj_set_width(cancel, LV_PCT(33));
    lv_obj_t *matrix = lv_btnmatrix_create(parent_screen);
    lv_obj_set_size(matrix, LV_PCT(100), 200);
    lv_btnmatrix_set_map(matrix, (const char **)keys);
    lv_obj_add_event_cb(matrix, secret_key_clicked, LV_EVENT_VALUE_CHANGED, NULL);
}

static void review_clicked(lv_event_t *event)
{
    (void)event;
    if (!capture_fields()) return;
    bool ok = collection_account_prepare(form.index,
        (totp_text_t){form.fields.issuer, strlen(form.fields.issuer)},
        (totp_text_t){form.fields.account, strlen(form.fields.account)},
        (totp_text_t){form.secret, form.secret_length}, form.replace_secret,
        form.fields.algorithm, form.fields.digits, form.fields.period);
    if (ok) {
        vault_crypto_clear(form.secret, sizeof(form.secret));
        form.secret_length = 0;
        collection_ui_redraw();
    } else {
        lv_label_set_text(status, error_text());
        lv_obj_scroll_to_view(status, LV_ANIM_OFF);
    }
}

static void duplicate_account(void)
{
    lv_obj_t *title = label(parent_screen, "Account already exists", false);
#if LV_FONT_MONTSERRAT_20
    lv_obj_set_style_text_font(title, &lv_font_montserrat_20, 0);
#endif
    lv_obj_set_style_text_color(title, lv_color_hex(0xFF827D), 0);
    label(parent_screen, "This issuer and account name are already in your collection.", false);
    lv_obj_t *actions = ui_flow(parent_screen, LV_FLEX_FLOW_ROW, LV_PCT(100), 52, 8);
    lv_obj_t *retry = ui_button(actions, "Scan again", scan_clicked, (void *)(uintptr_t)scan_qvga);
    lv_obj_set_size(retry, LV_PCT(48), 52);
    ui_primary(retry);
    lv_obj_t *back = ui_button(actions, "Back to accounts", event_clicked, (void *)(uintptr_t)APP_EVENT_CANCEL);
    lv_obj_set_size(back, LV_PCT(48), 52);
    status = label(parent_screen, "", false);
}

static void account_editor(void)
{
    if (form.secret_page) {
        secret_editor();
        return;
    }
    label(parent_screen, form.index == SIZE_MAX ? "Add TOTP account" : "Edit TOTP account", false);
    if (form.index == SIZE_MAX) {
        collection_result_t last = collection_last_result();
        if (last == COLLECTION_RESULT_CAMERA || last == COLLECTION_RESULT_BUSY)
            label(parent_screen, error_text(), false);
        lv_obj_t *scan_options = ui_flow(parent_screen, LV_FLEX_FLOW_ROW, LV_PCT(100), 44, 6);
        lv_obj_set_width(ui_button(scan_options, "Scan QR (VGA)", scan_clicked, NULL), LV_PCT(49));
        lv_obj_set_width(ui_button(scan_options, "Scan QR (QVGA)", scan_clicked, (void *)(uintptr_t)1), LV_PCT(49));
    }
    lv_obj_t *names = ui_flow(parent_screen, LV_FLEX_FLOW_ROW, LV_PCT(100), LV_SIZE_CONTENT, 6);
    lv_obj_t *issuer_col = ui_flow(names, LV_FLEX_FLOW_COLUMN, LV_PCT(49), LV_SIZE_CONTENT, 3);
    lv_obj_t *account_col = ui_flow(names, LV_FLEX_FLOW_COLUMN, LV_PCT(49), LV_SIZE_CONTENT, 3);
    issuer_input = text_field(issuer_col, "Issuer (optional)", form.fields.issuer, TOTP_FIELD_MAX);
    account_input = text_field(account_col, "Account name", form.fields.account, TOTP_FIELD_MAX);

    lv_obj_t *parameters = ui_flow(parent_screen, LV_FLEX_FLOW_ROW, LV_PCT(100), LV_SIZE_CONTENT, 6);
    lv_obj_t *algorithm_col = ui_flow(parameters, LV_FLEX_FLOW_COLUMN, LV_PCT(32), LV_SIZE_CONTENT, 3);
    lv_obj_t *digits_col = ui_flow(parameters, LV_FLEX_FLOW_COLUMN, LV_PCT(32), LV_SIZE_CONTENT, 3);
    lv_obj_t *period_col = ui_flow(parameters, LV_FLEX_FLOW_COLUMN, LV_PCT(32), LV_SIZE_CONTENT, 3);
    label(algorithm_col, "Algorithm", false);
    algorithm_input = lv_dropdown_create(algorithm_col);
    lv_obj_set_width(algorithm_input, LV_PCT(100));
    lv_dropdown_set_options_static(algorithm_input, "SHA1\nSHA256\nSHA512");
    lv_dropdown_set_selected(algorithm_input, form.fields.algorithm);
    label(digits_col, "Digits", false);
    digits_input = lv_dropdown_create(digits_col);
    lv_obj_set_width(digits_input, LV_PCT(100));
    lv_dropdown_set_options_static(digits_input, "6\n8");
    lv_dropdown_set_selected(digits_input, form.fields.digits == 8);
    char period[12];
    snprintf(period, sizeof(period), "%u", form.fields.period);
    period_input = text_field(period_col, "Period (seconds)", period, 3);
    lv_textarea_set_accepted_chars(period_input, "0123456789");
    if (form.index != SIZE_MAX && !form.replace_secret)
        label(parent_screen, "Existing secret retained", false);
    else {
        lv_obj_t *count = label(parent_screen, "", false);
        lv_label_set_text_fmt(count, "%u secret characters entered", (unsigned)form.secret_length);
    }
    bool editing = form.index != SIZE_MAX;
    bool replacing = editing && form.replace_secret;
    lv_obj_t *actions = ui_flow(parent_screen, LV_FLEX_FLOW_ROW, LV_PCT(100), 44, 6);
    lv_obj_t *secret = ui_button(actions, !editing ? "Enter secret" : replacing ? "Edit secret" : "Replace secret", secret_clicked, NULL);
    lv_obj_set_width(secret, 0);
    lv_obj_set_flex_grow(secret, 1);
    if (replacing) {
        lv_obj_t *keep = ui_button(actions, "Keep secret", keep_secret_clicked, NULL);
        lv_obj_set_width(keep, 0);
        lv_obj_set_flex_grow(keep, 1);
    }
    lv_obj_t *review = ui_button(actions, replacing ? "Review" : "Review account", review_clicked, NULL);
    lv_obj_set_width(review, 0);
    lv_obj_set_flex_grow(review, 1);
    ui_primary(review);
    lv_obj_t *cancel = ui_button(actions, "Cancel", event_clicked, (void *)(uintptr_t)APP_EVENT_CANCEL);
    lv_obj_set_width(cancel, 0);
    lv_obj_set_flex_grow(cancel, 1);
    if (editing) {
        lv_obj_t *trash = ui_button(actions, LV_SYMBOL_TRASH, event_clicked,
                                    (void *)(uintptr_t)APP_EVENT_CONFIRM_ACCOUNT_DELETE);
        lv_obj_set_width(trash, 52);
        lv_obj_set_style_text_color(lv_obj_get_child(trash, 0), lv_color_hex(0xFF827D), 0);
        lv_obj_set_style_border_color(trash, lv_color_hex(0xFF827D), 0);
#if LV_FONT_MONTSERRAT_20
        lv_obj_set_style_text_font(lv_obj_get_child(trash, 0), &lv_font_montserrat_20, 0);
#endif
    }
    status = label(parent_screen, "", false);

    keyboard = lv_keyboard_create(parent_screen);
    lv_obj_set_size(keyboard, LV_PCT(100), 158);
    lv_obj_add_flag(keyboard, LV_OBJ_FLAG_FLOATING);
    lv_obj_align(keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_textarea(keyboard, NULL);
    lv_obj_add_event_cb(keyboard, keyboard_done, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(keyboard, keyboard_done, LV_EVENT_CANCEL, NULL);
    lv_obj_add_flag(keyboard, LV_OBJ_FLAG_HIDDEN);
}

static void save_clicked(lv_event_t *event)
{
    (void)event;
    size_t index = form.index;
    if (collection_account_save()) {
        if (index == SIZE_MAX) scroll_position = LV_COORD_MAX;
        collection_ui_redraw();
    } else lv_label_set_text(status, error_text());
}

static void delete_clicked(lv_event_t *event)
{
    (void)event;
    if (collection_account_delete(form.index)) collection_ui_redraw();
    else lv_label_set_text(status, error_text());
}

static void confirm(bool removing)
{
    bool ok = removing ? collection_account_view(form.index, &confirmation) : collection_draft_view(&confirmation);
    if (!ok) {
        label(parent_screen, "Account unavailable.", false);
        ui_button(parent_screen, "Cancel", event_clicked, (void *)(uintptr_t)APP_EVENT_CANCEL);
        return;
    }
    label(parent_screen, removing ? "Delete this account?" : "Confirm account", false);
    if (confirmation.issuer[0]) label(parent_screen, confirmation.issuer, true);
    label(parent_screen, confirmation.account, true);
    if (!removing) {
        const char *algorithm = confirmation.algorithm == TOTP_SHA1 ? "SHA1" :
                                confirmation.algorithm == TOTP_SHA256 ? "SHA256" : "SHA512";
        lv_obj_t *parameters = label(parent_screen, "", false);
        lv_label_set_text_fmt(parameters, "%s / %u digits / %u seconds", algorithm,
                              confirmation.digits, confirmation.period);
        label(parent_screen, form.replace_secret ? "Secret entered (hidden)" : "Existing secret retained", false);
    }
    lv_obj_t *actions = ui_flow(parent_screen, LV_FLEX_FLOW_ROW, LV_PCT(100), 44, 6);
    lv_obj_t *confirm_button = ui_button(actions, removing ? "Confirm delete" : "Save account",
                                         removing ? delete_clicked : save_clicked, NULL);
    lv_obj_set_width(confirm_button, LV_PCT(49));
    if (removing) {
        lv_obj_set_style_bg_color(confirm_button, lv_color_hex(0xFF827D), LV_STATE_DEFAULT);
        lv_obj_set_style_bg_color(confirm_button, lv_color_hex(0xE46964), LV_STATE_PRESSED);
        lv_obj_set_style_text_color(lv_obj_get_child(confirm_button, 0), lv_color_hex(0x101216), 0);
    } else ui_primary(confirm_button);
    lv_obj_set_width(ui_button(actions, "Cancel", event_clicked, (void *)(uintptr_t)APP_EVENT_CANCEL), LV_PCT(49));
    status = label(parent_screen, "", false);
}

void account_ui_render(lv_obj_t *parent, app_state_t state, bool duplicate_scan,
                       lv_event_cb_t settings_clicked)
{
    parent_screen = parent;
    switch (state) {
    case APP_STATE_UNLOCKED:
    case APP_STATE_CLOCK_INVALID:
        if (selected_account != SIZE_MAX && !edit_mode &&
            collection_account_view(selected_account, &confirmation)) {
            account_code_view();
        } else {
            selected_account = SIZE_MAX;
            account_list(settings_clicked);
        }
        break;
    case APP_STATE_SCAN_ACCOUNT:
        scan_ui_render(parent_screen, scan_qvga);
        break;
    case APP_STATE_MANUAL_ACCOUNT:
    case APP_STATE_EDIT_ACCOUNT:
        if (duplicate_scan) duplicate_account();
        else account_editor();
        break;
    case APP_STATE_CONFIRM_ACCOUNT:
        confirm(false);
        break;
    case APP_STATE_CONFIRM_DELETE:
        confirm(true);
        break;
    default: break;
    }
}

void account_ui_update(int64_t utc)
{
    displayed_utc = utc;
    if (detail_code_label) {
        totp_display_t display;
        bool valid = collection_account_code(selected_account, utc, &detail_cache, &display) == TOTP_OK;
        char masked[TOTP_CODE_MAX + 1] = {0};
        memset(masked, '*', confirmation.digits == 8 ? 8 : 6);
        const char *code = valid ? display.code : masked;
        if (strcmp(detail_code, code)) {
            vault_crypto_clear(detail_code, sizeof(detail_code));
            memcpy(detail_code, code, strlen(code) + 1);
            lv_label_set_text_static(detail_code_label, detail_code);
        }
        char countdown[24];
        if (valid) snprintf(countdown, sizeof(countdown), "%u s", display.seconds_left);
        else snprintf(countdown, sizeof(countdown), "UTC unavailable");
        if (strcmp(lv_label_get_text(detail_countdown), countdown))
            lv_label_set_text(detail_countdown, countdown);
        if (valid && display.seconds_left > 1) lv_obj_clear_state(detail_type, LV_STATE_DISABLED);
        else lv_obj_add_state(detail_type, LV_STATE_DISABLED);
        totp_display_clear(&display);
        return;
    }
    for (unsigned i = 0; i < row_count; i++) {
        account_row_t *row = &rows[i];
        if (row->index == SIZE_MAX) continue;
        totp_display_t display;
        totp_result_t result = collection_account_code(row->index, utc, &row->cache, &display);
        char masked[TOTP_CODE_MAX + 1] = {0};
        memset(masked, '*', row->view.digits == 8 ? 8 : 6);
        const char *code = masked;
        char countdown[24] = "";
        if (result == TOTP_OK) snprintf(countdown, sizeof(countdown), "%u s", display.seconds_left);
        if (strcmp(row->code, code)) {
            vault_crypto_clear(row->code, sizeof(row->code));
            memcpy(row->code, code, strlen(code) + 1);
            lv_label_set_text_static(row->code_label, row->code);
        }
        if (strcmp(row->countdown, countdown)) {
            snprintf(row->countdown, sizeof(row->countdown), "%s", countdown);
            lv_label_set_text_static(row->count_label, row->countdown);
        }
        totp_display_clear(&display);
    }
}

void account_ui_keyboard_update(void)
{
    bool allowed = !edit_mode && selected_account != SIZE_MAX && detail_code_label &&
        parent_screen && lv_scr_act() == parent_screen &&
        app_session_can_show_codes(app_controller_session());
    keyboard_update(allowed);
}

void account_ui_scan_update(void) { scan_ui_update(); }
