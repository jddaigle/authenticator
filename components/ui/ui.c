#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "board_status.h"
#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_flash_encrypt.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_secure_boot.h"
#include "esp_system.h"
#include "firmware_build_timestamp.h"
#include "nvs.h"
#include "panel_tests.h"
#include "storage.h"
#include "totp_diagnostic.h"
#include "crypto_tests.h"
#include "ui.h"
#include "collection_ui.h"
#include "collection.h"
#include "landscape_layout.h"

static const char *TAG = "hw_diag";
static lv_obj_t *dashboard;
static lv_obj_t *memory_label;
static lv_obj_t *touch_label;
static lv_obj_t *clock_label;
static lv_obj_t *persistence_label;
static lv_obj_t *battery_label;
static lv_obj_t *sd_label;
static lv_obj_t *sd_test_button;
static lv_obj_t *vault_test_button;
static lv_obj_t *clock_entry;
static lv_obj_t *clock_message;

static lv_obj_t *add_label(lv_obj_t *parent, const char *text)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_width(label, LV_PCT(100));
    lv_label_set_text(label, text);
    return label;
}

static lv_obj_t *add_button(lv_obj_t *parent, const char *text, lv_event_cb_t event, void *context)
{
    lv_obj_t *button = ui_button(parent, text, event, context);
    lv_obj_set_height(button, 39);
    ui_primary(button);
    return button;
}

static void format_size(char *out, size_t length, uint64_t bytes)
{
    const uint64_t mib = 1024u * 1024u;
    const uint64_t gib = 1024u * mib;
    uint64_t unit = bytes >= gib ? gib : mib;
    snprintf(out, length, "%" PRIu64 ".%u %s", bytes / unit,
             (unsigned)((bytes % unit) * 10 / unit), unit == gib ? "GiB" : "MiB");
}

static void refresh_memory(lv_obj_t *label)
{
    const uint32_t sram = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    const uint32_t psram = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    lv_label_set_text_fmt(label, "Free RAM      %u / %u KiB\nFree PSRAM   %u / %u KiB",
                          (unsigned)(heap_caps_get_free_size(sram) / 1024),
                          (unsigned)(heap_caps_get_total_size(sram) / 1024),
                          (unsigned)(heap_caps_get_free_size(psram) / 1024),
                          (unsigned)(heap_caps_get_total_size(psram) / 1024));
}

static void add_flash_status(lv_obj_t *parent)
{
    uint32_t physical;
    if (esp_flash_get_physical_size(NULL, &physical) != ESP_OK) {
        add_label(parent, "Flash size unavailable");
        return;
    }

    uint32_t partition_end = 0;
    for (esp_partition_iterator_t it = esp_partition_find(ESP_PARTITION_TYPE_ANY,
                                                         ESP_PARTITION_SUBTYPE_ANY, NULL);
         it; it = esp_partition_next(it)) {
        const esp_partition_t *partition = esp_partition_get(it);
        uint32_t end = partition->address + partition->size;
        if (end > partition_end) {
            partition_end = end;
        }
    }
    char flash[20];
    char spare[20];
    format_size(flash, sizeof(flash), physical);
    format_size(spare, sizeof(spare), physical > partition_end ? physical - partition_end : 0);
    lv_label_set_text_fmt(add_label(parent, ""), "Flash   %s\nUnpartitioned tail   %s", flash, spare);
}

static void refresh_battery(void)
{
    board_battery_t battery;
    if (board_battery_read(&battery) != ESP_OK) {
        lv_label_set_text(battery_label, "Battery status unavailable");
        return;
    }
    const char *power = battery.vbus_good ? "USB power good" : "USB power not good";
    if (!battery.battery_detect_enabled || !battery.battery_present) {
        lv_label_set_text_fmt(battery_label, "Battery   %s\n%s",
                              battery.battery_detect_enabled ? "No pack detected" : "Detection off",
                              power);
        return;
    }

    const char *direction = "State unknown";
    switch (battery.current_direction) {
    case 0: direction = "Idle"; break;
    case 1: direction = "Charging"; break;
    case 2: direction = "Discharging"; break;
    }
    if (battery.percent >= 0) {
        lv_label_set_text_fmt(battery_label, "Battery   %s, %d%%\n%s",
                              direction, battery.percent, power);
    } else {
        lv_label_set_text_fmt(battery_label, "Battery   %s, level unavailable\n%s", direction, power);
    }
}

static board_rtc_state_t refresh_clock(time_t *utc)
{
    board_rtc_state_t state = board_rtc_read(utc);
    if (state == BOARD_RTC_RUNNING) {
        char date[32];
        struct tm calendar;
        gmtime_r(utc, &calendar);
        strftime(date, sizeof(date), "%Y-%m-%d %H:%M:%S UTC", &calendar);
        lv_label_set_text_fmt(clock_label, "PCF85063A   Available\n%s", date);
    } else {
        const char *status = state == BOARD_RTC_UNAVAILABLE ? "No I2C response" :
                             state == BOARD_RTC_STOPPED ? "Clock stopped or lost power" :
                             "Invalid calendar";
        lv_label_set_text_fmt(clock_label, "RTC   %s\nUTC unavailable", status);
    }
    return state;
}

static void report_checkpoint(const char *message)
{
    lv_label_set_text(persistence_label, message);
    ESP_LOGI(TAG, "%s", message);
}

static void evaluate_checkpoint(board_rtc_state_t state, time_t boot_utc)
{
    time_t checkpoint;
    esp_err_t err = storage_rtc_checkpoint_read(&checkpoint);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        report_checkpoint("Retention   No checkpoint");
    } else if (err != ESP_OK) {
        report_checkpoint("Retention   Checkpoint unavailable");
    } else if (state == BOARD_RTC_UNAVAILABLE) {
        report_checkpoint("Retention   RTC did not respond");
    } else if (state != BOARD_RTC_RUNNING || boot_utc < checkpoint) {
        report_checkpoint("Retention   RTC lost or changed time");
    } else if (boot_utc == checkpoint) {
        report_checkpoint("Retention   Same second, retry");
    } else {
        char message[85];
        snprintf(message, sizeof(message), "Retention   Advanced by %" PRId64 " s at boot",
                 (int64_t)(boot_utc - checkpoint));
        report_checkpoint(message);
    }
}

static void save_checkpoint(time_t utc)
{
    esp_err_t err = storage_rtc_checkpoint_save(utc);
    report_checkpoint(err == ESP_OK ? "Retention   Saved, restart to check" :
                                      "Retention   Save failed");
}

static void checkpoint_clicked(lv_event_t *event)
{
    time_t utc;
    if (refresh_clock(&utc) == BOARD_RTC_RUNNING) {
        save_checkpoint(utc);
    } else {
        report_checkpoint("Retention   Set a valid UTC time first");
    }
}

static void close_clock_editor(lv_event_t *event)
{
    lv_scr_load_anim(dashboard, LV_SCR_LOAD_ANIM_NONE, 0, 0, true);
}

static int decimal_field(const char *digits, size_t length)
{
    int number = 0;
    for (size_t i = 0; i < length; i++) {
        number = number * 10 + digits[i] - '0';
    }
    return number;
}

static void clock_submit(lv_event_t *event)
{
    const char *text = lv_textarea_get_text(clock_entry);
    if (strlen(text) != 14) {
        lv_label_set_text(clock_message, "Enter all 14 digits.");
        return;
    }
    struct tm calendar = {
        .tm_year = decimal_field(text, 4) - 1900,
        .tm_mon = decimal_field(text + 4, 2) - 1,
        .tm_mday = decimal_field(text + 6, 2),
        .tm_hour = decimal_field(text + 8, 2),
        .tm_min = decimal_field(text + 10, 2),
        .tm_sec = decimal_field(text + 12, 2),
    };
    struct tm normalized = calendar;
    time_t utc = mktime(&normalized);
    if (calendar.tm_year < 100 || calendar.tm_year > 199 || utc == (time_t)-1 ||
        normalized.tm_year != calendar.tm_year || normalized.tm_mon != calendar.tm_mon ||
        normalized.tm_mday != calendar.tm_mday || normalized.tm_hour != calendar.tm_hour ||
        normalized.tm_min != calendar.tm_min || normalized.tm_sec != calendar.tm_sec) {
        lv_label_set_text(clock_message, "Use a valid UTC date in 2000-2099.");
        return;
    }
    if (board_rtc_set(utc) != ESP_OK) {
        lv_label_set_text(clock_message, "RTC write failed. Check I2C status.");
        return;
    }
    time_t observed;
    if (refresh_clock(&observed) != BOARD_RTC_RUNNING || observed < utc || observed > utc + 1) {
        lv_label_set_text(clock_message, "RTC readback failed.");
        return;
    }
    save_checkpoint(observed);
    close_clock_editor(event);
}

static void clock_digit_clicked(lv_event_t *event)
{
    unsigned digit = (unsigned)(uintptr_t)lv_event_get_user_data(event);
    if (digit == UI_NUMPAD_BACKSPACE) lv_textarea_del_char(clock_entry);
    else lv_textarea_add_char(clock_entry, '0' + digit);
    lv_label_set_text(clock_message, "");
}

static void open_clock_editor(lv_event_t *event)
{
    (void)event;
    lv_obj_t *screen = lv_obj_create(NULL);
    lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_hor(screen, 12, 0);
    lv_obj_set_style_pad_ver(screen, 0, 0);
    lv_obj_t *body = ui_flow(screen, LV_FLEX_FLOW_ROW, LV_PCT(100), LV_PCT(100), 8);
    lv_obj_t *form = ui_flow(body, LV_FLEX_FLOW_COLUMN, 148, LV_PCT(100), 7);
    lv_obj_set_style_pad_ver(form, 12, 0);
    lv_obj_add_flag(form, LV_OBJ_FLAG_SCROLLABLE);

    add_label(form, "Set UTC\nYYYYMMDDhhmmss");
    clock_entry = lv_textarea_create(form);
    lv_obj_set_width(clock_entry, LV_PCT(100));
    lv_obj_set_style_pad_left(clock_entry, 6, 0);
    lv_obj_set_style_pad_right(clock_entry, 6, 0);
    lv_textarea_set_one_line(clock_entry, true);
    lv_textarea_set_accepted_chars(clock_entry, "0123456789");
    lv_textarea_set_max_length(clock_entry, 14);
    lv_textarea_set_placeholder_text(clock_entry, "YYYYMMDDhhmmss");
    clock_message = add_label(form, "");
    add_button(form, "Save UTC", clock_submit, NULL);
    ui_button(form, "Cancel", close_clock_editor, NULL);

    ui_numeric_keypad(body, clock_digit_clicked);
    lv_obj_add_event_cb(clock_entry, clock_submit, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(clock_entry, close_clock_editor, LV_EVENT_CANCEL, NULL);
    lv_scr_load(screen);
}

static void sd_clicked(lv_event_t *event)
{
    esp_err_t err = storage_sd_start(lv_event_get_user_data(event) != NULL);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "MicroSD request: %s", esp_err_to_name(err));
    }
}

static void vault_test_clicked(lv_event_t *event)
{
    (void)event;
    esp_err_t err = storage_vault_test_start();
    if (err != ESP_OK) ESP_LOGW(TAG, "Vault test request: %s", esp_err_to_name(err));
}

static const char *artifact_text(vault_artifact_state_t state)
{
    switch (state) {
    case VAULT_ARTIFACT_ABSENT: return "Absent";
    case VAULT_ARTIFACT_MALFORMED: return "Malformed";
    case VAULT_ARTIFACT_UNVERIFIED: return "Needs unlock";
    case VAULT_ARTIFACT_VERIFIED: return "Verified";
    case VAULT_ARTIFACT_AUTH_FAILED: return "Auth failed";
    }
    return "Unknown";
}

static const char *vault_test_text(storage_sd_snapshot_t card)
{
    if (card.vault_test_running) return "Saving / verifying...";
    if (!card.vault_test_done) return "Pending";
    switch (card.vault_test) {
    case VAULT_REPO_OK: return "Pass";
    case VAULT_REPO_FULL: return "Card full";
    case VAULT_REPO_READ_ONLY: return "Read-only";
    case VAULT_REPO_CANCELLED: return "Cancelled";
    case VAULT_REPO_CONFLICT: return "Conflict";
    case VAULT_REPO_CAPACITY: return "Insufficient memory";
    case VAULT_REPO_AUTH: return "Authentication failed";
    default: return "Storage error";
    }
}

static const char *sd_state_text(storage_sd_snapshot_t card)
{
    switch (card.state) {
    case STORAGE_SD_CHECKING: return "Checking";
    case STORAGE_SD_NO_RESPONSE: return "No card response";
    case STORAGE_SD_REMOVED: return "Card removed or unresponsive";
    case STORAGE_SD_PROBE_FAILED: return "Card probe failed";
    case STORAGE_SD_MOUNT_FAILED: return "FAT mount failed";
    case STORAGE_SD_UNSUPPORTED: return "FAT32 required";
    case STORAGE_SD_READY:
        if (card.error != ESP_OK) {
            return "FAT32 inspection failed";
        }
        if (card.read_only) {
            return "FAT32 read-only";
        }
        return card.free_bytes == 0 ? "FAT32 full" : "FAT32 ready";
    }
    return "Unknown";
}

static const char *test_result(esp_err_t err)
{
    switch (err) {
    case ESP_OK: return "Pass";
    case ESP_ERR_NOT_FINISHED: return "Pending";
    case ESP_ERR_NOT_ALLOWED: return "Read-only";
    case ESP_ERR_NO_MEM: return "Full";
    case ESP_ERR_INVALID_STATE: return "Cancelled";
    default: return "Fail";
    }
}

static void set_enabled(lv_obj_t *button, bool enabled)
{
    if (enabled) {
        lv_obj_clear_state(button, LV_STATE_DISABLED);
    } else {
        lv_obj_add_state(button, LV_STATE_DISABLED);
    }
}

static void show_sd_snapshot(void)
{
    const storage_sd_snapshot_t card = storage_sd_snapshot();
    const bool writable = card.state == STORAGE_SD_READY && card.error == ESP_OK &&
                          !card.read_only && card.free_bytes > 0;
    const bool test_available = writable && !storage_sd_test_pending();
    set_enabled(sd_test_button, test_available);
    set_enabled(vault_test_button, test_available);

    char line[460];
    if (card.state == STORAGE_SD_READY) {
        char total[20] = "Unknown";
        char free[20] = "Unknown";
        if (card.total_bytes > 0) {
            format_size(total, sizeof(total), card.total_bytes);
            format_size(free, sizeof(free), card.free_bytes);
        }
        const char *collection = card.collection == STORAGE_COLLECTION_ARTIFACTS ? "Files detected" :
                                 card.collection == STORAGE_COLLECTION_EMPTY ? "No vault files" : "Unknown";
        if (card.collection == STORAGE_COLLECTION_ARTIFACTS) {
            if (card.legacy_artifact) collection = "Legacy artifact";
            else if (card.artifacts[VAULT_FILE_CURRENT] == VAULT_ARTIFACT_ABSENT)
                collection = card.artifacts[VAULT_FILE_BACKUP] == VAULT_ARTIFACT_ABSENT ?
                             "Interrupted initialization" : "Current missing";
            else if (card.artifacts[VAULT_FILE_CURRENT] == VAULT_ARTIFACT_MALFORMED)
                collection = "Current malformed";
            else if (card.artifacts[VAULT_FILE_TEMP] != VAULT_ARTIFACT_ABSENT)
                collection = "Staged file needs review";
        }
        snprintf(line, sizeof(line), "MicroSD   %s\nFAT capacity   %s\nFree space      %s\nCollection   %s\n"
                 "vault.dat   %s\nvault.bak   %s\nvault.tmp   %s\n\n"
                 "Write + sync   %s\nRead + compare   %s\nCleanup   %s\nVault transaction   %s",
                 sd_state_text(card), total, free, collection,
                 card.error == ESP_OK ? artifact_text(card.artifacts[VAULT_FILE_CURRENT]) : "Unknown",
                 card.error == ESP_OK ? artifact_text(card.artifacts[VAULT_FILE_BACKUP]) : "Unknown",
                 card.error == ESP_OK ? artifact_text(card.artifacts[VAULT_FILE_TEMP]) : "Unknown",
                 test_result(card.write),
                 test_result(card.read), card.cleanup == ESP_OK ? "OK" : test_result(card.cleanup),
                 vault_test_text(card));
    } else {
        snprintf(line, sizeof(line), "MicroSD   %s\nCapacity unavailable", sd_state_text(card));
    }
    if (strcmp(lv_label_get_text(sd_label), line) != 0) {
        lv_label_set_text(sd_label, line);
    }
}

static void refresh_fast(lv_timer_t *timer)
{
    show_sd_snapshot();
    crypto_tests_update();
    board_touch_t touch = board_touch_status();
    char line[48] = "Touch   Awaiting first contact";
    if (touch.sampled) {
        snprintf(line, sizeof(line), "Touch   X %d   Y %d   %s", touch.x, touch.y,
                 touch.pressed ? "Down" : "Last");
    }
    if (strcmp(lv_label_get_text(touch_label), line) != 0) {
        lv_label_set_text(touch_label, line);
    }
}

static lv_obj_t *totp_results_label;
static lv_obj_t *totp_code_label;
static lv_obj_t *totp_countdown_label;
static lv_obj_t *totp_time_label;
static totp_cache_t demo_cache;

static void run_totp_selftest(lv_event_t *event)
{
    (void)event;
    totp_diagnostic_result_t result = totp_diagnostic_run();
    bool passed = result.rfc6238_passed == 18 && result.rfc4226_passed == 10 &&
                  result.parser_passed == result.parser_total;
    lv_label_set_text_fmt(totp_results_label,
                          "Self-test: %s\nRFC 6238    %u/18\nRFC 4226    %u/10\nProvisioning    %u/%u",
                          passed ? "PASS" : "FAIL", result.rfc6238_passed,
                          result.rfc4226_passed, result.parser_passed, result.parser_total);
    ESP_LOGI(TAG, "TOTP self-test %s: RFC6238=%u/18 RFC4226=%u/10 parser=%u/%u",
             passed ? "PASS" : "FAIL", result.rfc6238_passed, result.rfc4226_passed,
             result.parser_passed, result.parser_total);
}

static void refresh_totp_demo(void)
{
    time_t utc = 0;
    totp_display_t display;
    if (board_rtc_read(&utc) != BOARD_RTC_RUNNING) {
        totp_diagnostic_live(-1, &demo_cache, &display);
        lv_label_set_text(totp_code_label, "------");
        lv_label_set_text(totp_time_label, "Set UTC on System tab");
        lv_label_set_text(totp_countdown_label, "Clock unavailable");
        return;
    }
    if (totp_diagnostic_live(utc, &demo_cache, &display) != TOTP_OK) {
        lv_label_set_text(totp_code_label, "------");
        lv_label_set_text(totp_countdown_label, "TOTP error");
        return;
    }
    struct tm calendar;
    char time_text[32];
    gmtime_r(&utc, &calendar);
    strftime(time_text, sizeof(time_text), "%Y-%m-%d %H:%M:%S UTC", &calendar);
    lv_label_set_text(totp_time_label, time_text);
    lv_label_set_text(totp_code_label, display.code);
    lv_label_set_text_fmt(totp_countdown_label, "Next code in %u s", display.seconds_left);
    totp_display_clear(&display);
}

static void refresh_slow(lv_timer_t *timer)
{
    lv_obj_t *tabs = timer->user_data;
    if (lv_scr_act() == dashboard && lv_tabview_get_tab_act(tabs) == 0) {
        time_t utc;
        refresh_clock(&utc);
        refresh_battery();
        refresh_memory(memory_label);
    }
    if (lv_scr_act() == dashboard && lv_tabview_get_tab_act(tabs) == 3) {
        refresh_totp_demo();
    } else {
        totp_cache_clear(&demo_cache);
    }
}

static void setup_page(lv_obj_t *page)
{
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(page, 14, 0);
    lv_obj_set_style_pad_row(page, 12, 0);
}

static void open_collection(lv_event_t *event)
{
    (void)event;
    collection_ui_show();
}

void ui_show_diagnostics(void)
{
#if LV_USE_THEME_DEFAULT
    lv_disp_t *display = lv_disp_get_default();
    lv_theme_t *theme = lv_theme_default_init(display, lv_color_hex(UI_ACCENT_GREEN),
                                               lv_color_hex(0x343B44), true, LV_FONT_DEFAULT);
    lv_disp_set_theme(display, theme);
#endif
    // Capture the RTC before any screen interaction can modify it.
    time_t boot_utc = 0;
    board_rtc_state_t boot_rtc = board_rtc_read(&boot_utc);
    dashboard = lv_scr_act();
    lv_obj_t *tabs = lv_tabview_create(dashboard, LV_DIR_TOP, 47);
    lv_obj_t *sys_tab = lv_tabview_add_tab(tabs, "System");
    lv_obj_t *sd_tab = lv_tabview_add_tab(tabs, "MicroSD");
    lv_obj_t *test_tab = lv_tabview_add_tab(tabs, "Screen");
    lv_obj_t *totp_tab = lv_tabview_add_tab(tabs, "TOTP");
    // Keep slider, coordinate tests and vertical scrolling independent of tab gestures.
    lv_obj_clear_flag(lv_tabview_get_content(tabs), LV_OBJ_FLAG_SCROLLABLE);
    setup_page(sys_tab);
    setup_page(sd_tab);
    setup_page(test_tab);
    setup_page(totp_tab);

    add_label(sys_tab, "Waveshare Type B  /  Settings");
    add_button(sys_tab, "Authenticator", open_collection, NULL);
    if (collection_test_mode()) add_label(sys_tab, "Device key mode: Test root");
    else add_label(sys_tab, collection_root_available() ?
                   "Device key mode: Protected HMAC" : "Device key mode: Protected HMAC unavailable");
    lv_label_set_text_fmt(add_label(sys_tab, ""), "Flash encryption: %s\nSecure Boot: %s",
                          esp_flash_encryption_enabled() ? "On" : "Off",
                          esp_secure_boot_enabled() ? "On" : "Off");
    const char *firmware_version = esp_app_get_description()->version;
    ESP_LOGI(TAG, "Firmware %s, built %s", firmware_version, FIRMWARE_BUILD_TIMESTAMP);
    lv_label_set_text_fmt(add_label(sys_tab, ""),
                          "Firmware   %s\nBuilt   %s\nESP-IDF     %s\nLVGL        %d.%d.%d",
                          firmware_version, FIRMWARE_BUILD_TIMESTAMP, esp_get_idf_version(),
                          LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR, LVGL_VERSION_PATCH);
    memory_label = add_label(sys_tab, "");
    refresh_memory(memory_label);
    add_flash_status(sys_tab);

    esp_chip_info_t chip;
    esp_chip_info(&chip);
    lv_label_set_text_fmt(add_label(sys_tab, ""), "Wi-Fi   %s\nBluetooth   %s",
                          chip.features & CHIP_FEATURE_WIFI_BGN ? "2.4 GHz / Off" : "Unavailable",
                          chip.features & CHIP_FEATURE_BLE ? "LE / Off" : "Unavailable");

    battery_label = add_label(sys_tab, "");
    refresh_battery();
    clock_label = add_label(sys_tab, "");
    time_t utc;
    refresh_clock(&utc);
    persistence_label = add_label(sys_tab, "");
    evaluate_checkpoint(boot_rtc, boot_utc);
    add_button(sys_tab, "Set UTC", open_clock_editor, NULL);
    add_button(sys_tab, "Save RTC checkpoint", checkpoint_clicked, NULL);

    sd_label = add_label(sd_tab, "");
    add_button(sd_tab, "Check card", sd_clicked, NULL);
    sd_test_button = add_button(sd_tab, "Run write and read test", sd_clicked, sd_tab);
    vault_test_button = add_button(sd_tab, "Run vault transaction test", vault_test_clicked, NULL);
    add_label(sd_tab, "Use a test card. Wait for the result\nbefore removing it.");
    show_sd_snapshot();

    touch_label = add_label(test_tab, "Touch   Awaiting first contact");
    panel_tests_add(test_tab);

    add_label(totp_tab, "TOTP diagnostics");
    totp_results_label = add_label(totp_tab, "");
    add_button(totp_tab, "Run self-test", run_totp_selftest, NULL);
    add_label(totp_tab, "Public RFC demo / SHA1 / 30s");
    totp_time_label = add_label(totp_tab, "");
    totp_code_label = add_label(totp_tab, "------");
    lv_obj_set_style_text_font(totp_code_label, &lv_font_montserrat_20, 0);
    totp_countdown_label = add_label(totp_tab, "");
    crypto_tests_add(totp_tab);
    run_totp_selftest(NULL);
    refresh_totp_demo();
    lv_timer_create(refresh_fast, 100, NULL);
    lv_timer_create(refresh_slow, 1000, tabs);
}

void ui_show_collection(void) { collection_ui_init(dashboard); }
void ui_update_collection(void) { collection_ui_update(); }
void ui_clear_collection(app_effects_t effects) { collection_ui_clear(effects); }
