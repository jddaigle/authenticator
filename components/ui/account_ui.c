#include "account_ui.h"
#include "scan_ui.h"
#include "landscape_layout.h"
#include "collection_ui.h"
#include "collection.h"
#include "vault.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

enum { PAGE_ROWS = 6, SECRET_CHARS = (TOTP_SECRET_MAX * 8 + 4) / 5 };

typedef struct {
    size_t index;
    collection_account_view_t view;
    char code[TOTP_CODE_MAX + 1];
    char countdown[24];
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
static account_row_t rows[PAGE_ROWS];
static unsigned row_count, page;
static bool scan_qvga;
static char name[TOTP_FIELD_MAX + 1];
static collection_account_view_t confirmation;
static lv_obj_t *parent_screen, *issuer_input, *account_input, *period_input, *keyboard;
static lv_obj_t *algorithm_input, *digits_input, *status, *secret_count;

static lv_obj_t *label(lv_obj_t *parent, const char *text, bool use_static)
{
    lv_obj_t *object = lv_label_create(parent);
    lv_obj_set_width(object, LV_PCT(100));
    lv_label_set_long_mode(object, LV_LABEL_LONG_WRAP);
    if (use_static) lv_label_set_text_static(object, text);
    else lv_label_set_text(object, text);
    return object;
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
    issuer_input = account_input = period_input = keyboard = NULL;
    algorithm_input = digits_input = status = secret_count = NULL;
    parent_screen = NULL;
}

void account_ui_clear(app_effects_t effects)
{
    if (effects & (APP_EFFECT_CLEAR_INPUT | APP_EFFECT_CLEAR_SESSION)) {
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
        page = 0;
        clear_display();
    }
}

static const char *error_text(void)
{
    switch (collection_last_result()) {
    case COLLECTION_RESULT_DUPLICATE: return "An account with this issuer and name already exists.";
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

static void add_clicked(lv_event_t *event)
{
    (void)event;
    dispatch(APP_EVENT_START_ACCOUNT_MANUAL);
    if (app_controller_session()->state != APP_STATE_MANUAL_ACCOUNT) return;
    form.index = SIZE_MAX;
    form.fields.algorithm = TOTP_SHA1;
    form.fields.digits = 6;
    form.fields.period = 30;
    form.replace_secret = true;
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

static void edit_clicked(lv_event_t *event)
{
    size_t index = (size_t)(uintptr_t)lv_event_get_user_data(event);
    vault_crypto_clear(&form, sizeof(form));
    if (!collection_account_view(index, &form.fields)) return;
    form.index = index;
    dispatch(APP_EVENT_OPEN_ACCOUNT_EDIT);
}

static void page_clicked(lv_event_t *event)
{
    if ((uintptr_t)lv_event_get_user_data(event)) page++;
    else if (page) page--;
    collection_ui_redraw();
}

static void account_list(void)
{
    unsigned count = collection_account_count();
    if (collection_name(name)) label(parent_screen, name, true);
    lv_obj_t *actions = ui_flow(parent_screen, LV_FLEX_FLOW_ROW, LV_PCT(100), 44, 6);
    lv_obj_t *add = ui_button(actions, "+ Add account", add_clicked, NULL);
    lv_obj_set_width(add, LV_PCT(38));
    ui_primary(add);
    if (count >= VAULT_MAX_ACCOUNTS) lv_obj_add_state(add, LV_STATE_DISABLED);
    lv_obj_t *scan = ui_button(actions, "Scan QR", scan_clicked, NULL);
    lv_obj_set_width(scan, LV_PCT(33));
    if (count >= VAULT_MAX_ACCOUNTS) lv_obj_add_state(scan, LV_STATE_DISABLED);
    lv_obj_t *lock = ui_button(actions, "Lock", event_clicked, (void *)(uintptr_t)APP_EVENT_LOCK);
    lv_obj_set_width(lock, LV_PCT(25));
    status = label(parent_screen, "", false);
    if (!app_controller_session()->clock_trusted)
        label(parent_screen, "UTC unavailable. Set UTC in System diagnostics.", false);
    if (!count) {
        page = 0;
        label(parent_screen, "No accounts. Add a TOTP account to get started.", false);
        return;
    }
    unsigned pages = (count + PAGE_ROWS - 1) / PAGE_ROWS;
    if (page >= pages) page = pages - 1;
    if (pages > 1) {
        char page_text[32];
        snprintf(page_text, sizeof(page_text), "Accounts %u / %u", page + 1, pages);
        label(parent_screen, page_text, false);
        lv_obj_t *nav = lv_obj_create(parent_screen);
        lv_obj_set_size(nav, LV_PCT(100), 46);
        lv_obj_set_flex_flow(nav, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_all(nav, 0, 0);
        lv_obj_set_style_border_width(nav, 0, 0);
        lv_obj_set_style_bg_opa(nav, LV_OPA_TRANSP, 0);
        lv_obj_clear_flag(nav, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_t *previous = ui_button(nav, "Previous", page_clicked, NULL);
        lv_obj_set_width(previous, LV_PCT(47));
        if (!page) lv_obj_add_state(previous, LV_STATE_DISABLED);
        lv_obj_t *next = ui_button(nav, "Next", page_clicked, (void *)(uintptr_t)1);
        lv_obj_set_width(next, LV_PCT(47));
        if (page + 1 >= pages) lv_obj_add_state(next, LV_STATE_DISABLED);
    }
    lv_obj_t *cards = ui_flow(parent_screen, LV_FLEX_FLOW_ROW_WRAP, LV_PCT(100), LV_SIZE_CONTENT, 6);
    for (unsigned i = page * PAGE_ROWS; i < count && row_count < PAGE_ROWS; i++) {
        account_row_t *row = &rows[row_count];
        if (!collection_account_view(i, &row->view)) break;
        row->index = i;
        row_count++;
        lv_obj_t *card = lv_btn_create(cards);
        lv_obj_set_size(card, LV_PCT(49), LV_SIZE_CONTENT);
        lv_obj_set_style_bg_color(card, lv_color_hex(0x1D2127), 0);
        lv_obj_set_style_pad_all(card, 8, 0);
        lv_obj_set_style_pad_row(card, 3, 0);
        lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
        lv_obj_add_event_cb(card, edit_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        if (row->view.issuer[0]) {
            label(card, row->view.issuer, true);
        }
        label(card, row->view.account, true);
        memcpy(row->code, "------", 7);
        lv_obj_t *code_row = ui_flow(card, LV_FLEX_FLOW_ROW, LV_PCT(100), LV_SIZE_CONTENT, 4);
        lv_obj_set_flex_align(code_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        row->code_label = label(code_row, row->code, true);
        lv_obj_set_width(row->code_label, LV_PCT(67));
#if LV_FONT_MONTSERRAT_20
        lv_obj_set_style_text_font(row->code_label, &lv_font_montserrat_20, 0);
#endif
        row->count_label = label(code_row, row->countdown, true);
        lv_obj_set_width(row->count_label, LV_PCT(29));
        lv_obj_set_style_text_align(row->count_label, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_style_text_color(row->count_label, lv_color_hex(0xB5F52B), 0);
    }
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
    } else lv_label_set_text(status, error_text());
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
        if (last == COLLECTION_RESULT_CAMERA || last == COLLECTION_RESULT_DUPLICATE ||
            last == COLLECTION_RESULT_BUSY) label(parent_screen, error_text(), false);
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
    lv_obj_t *actions = ui_flow(parent_screen, LV_FLEX_FLOW_ROW, LV_PCT(100), 44, 6);
    lv_obj_set_width(ui_button(actions, form.index == SIZE_MAX ? "Enter secret" : "Replace secret", secret_clicked, NULL), LV_PCT(32));
    lv_obj_t *review = ui_button(actions, "Review account", review_clicked, NULL);
    lv_obj_set_width(review, LV_PCT(33));
    ui_primary(review);
    lv_obj_set_width(ui_button(actions, "Cancel", event_clicked, (void *)(uintptr_t)APP_EVENT_CANCEL), LV_PCT(31));
    if (form.index != SIZE_MAX) {
        lv_obj_t *edit_actions = ui_flow(parent_screen, LV_FLEX_FLOW_ROW, LV_PCT(100), 44, 6);
        if (form.replace_secret)
            lv_obj_set_width(ui_button(edit_actions, "Keep existing secret", keep_secret_clicked, NULL), LV_PCT(49));
        lv_obj_set_width(ui_button(edit_actions, "Delete account", event_clicked, (void *)(uintptr_t)APP_EVENT_CONFIRM_ACCOUNT_DELETE), LV_PCT(49));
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
    unsigned count = collection_account_count();
    if (collection_account_save()) {
        if (index == SIZE_MAX) page = count / PAGE_ROWS;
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

void account_ui_render(lv_obj_t *parent, app_state_t state)
{
    parent_screen = parent;
    switch (state) {
    case APP_STATE_UNLOCKED:
    case APP_STATE_CLOCK_INVALID:
        account_list();
        break;
    case APP_STATE_SCAN_ACCOUNT:
        scan_ui_render(parent_screen, scan_qvga);
        break;
    case APP_STATE_MANUAL_ACCOUNT:
    case APP_STATE_EDIT_ACCOUNT:
        account_editor();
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
    for (unsigned i = 0; i < row_count; i++) {
        account_row_t *row = &rows[i];
        totp_display_t display;
        totp_result_t result = collection_account_code(row->index, utc, &row->cache, &display);
        const char *code = result == TOTP_OK ? display.code : "------";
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

void account_ui_scan_update(void) { scan_ui_update(); }
