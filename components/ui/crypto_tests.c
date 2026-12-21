#include "crypto_tests.h"
#include "app_workers.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "vault_crypto_diagnostic.h"
#include "vault_crypto_esp.h"

#include <string.h>

typedef struct {
    vault_crypto_test_result_t tests;
    unsigned benchmark_ms;
    bool benchmark_ok;
    bool rng_ok;
} crypto_test_report_t;

static lv_obj_t *button;
static lv_obj_t *status;
static bool pending;

static void test_worker(const app_work_job_t *job, app_work_result_t *result)
{
    crypto_test_report_t report = {0};
    report.tests = vault_crypto_selftest();
    if (!app_workers_job_is_current(job)) return;
    int64_t start = esp_timer_get_time();
    report.benchmark_ok = vault_crypto_benchmark();
    report.benchmark_ms = (unsigned)((esp_timer_get_time() - start) / 1000);
    if (!app_workers_job_is_current(job)) return;

    uint8_t first[32], second[32];
    report.rng_ok = vault_random(vault_esp_random, NULL, first, sizeof(first)) == VAULT_CRYPTO_OK &&
                    vault_random(vault_esp_random, NULL, second, sizeof(second)) == VAULT_CRYPTO_OK &&
                    memcmp(first, second, sizeof(first)) != 0;
    vault_crypto_clear(first, sizeof(first));
    vault_crypto_clear(second, sizeof(second));
    memcpy(result->bytes, &report, sizeof(report));
    result->size = sizeof(report);
}

static void start_test(lv_event_t *event)
{
    (void)event;
    if (app_workers_submit(APP_WORK_KDF_DIAGNOSTIC, test_worker, NULL, 0)) {
        pending = true;
        lv_obj_add_state(button, LV_STATE_DISABLED);
        lv_label_set_text(status, "Running public crypto fixtures...");
    } else {
        lv_label_set_text(status, "Worker busy. Try again.");
    }
}

void crypto_tests_add(lv_obj_t *page)
{
    button = lv_btn_create(page);
    lv_obj_set_size(button, LV_PCT(100), 42);
    lv_obj_t *caption = lv_label_create(button);
    lv_label_set_text(caption, "Crypto self-test");
    lv_obj_center(caption);
    lv_obj_add_event_cb(button, start_test, LV_EVENT_CLICKED, NULL);
    status = lv_label_create(page);
    lv_obj_set_width(status, LV_PCT(100));
    lv_label_set_text(status, "Public fixtures only. No eFuse writes.");
}

void crypto_tests_update(void)
{
    if (!pending) return;
    app_work_result_t result;
    if (app_workers_poll(APP_WORK_KDF_DIAGNOSTIC, &result)) {
        if (result.size == sizeof(crypto_test_report_t)) {
            crypto_test_report_t report;
            memcpy(&report, result.bytes, sizeof(report));
            lv_label_set_text_fmt(status, "Crypto fixtures %u/%u\nPIN benchmark %s %u ms\nRNG smoke test %s",
                                  report.tests.passed, report.tests.total,
                                  report.benchmark_ok ? "OK" : "FAIL", report.benchmark_ms,
                                  report.rng_ok ? "PASS" : "FAIL");
            ESP_LOGI("crypto_diag", "fixtures=%u/%u benchmark=%s %u ms RNG smoke=%s",
                     report.tests.passed, report.tests.total,
                     report.benchmark_ok ? "OK" : "FAIL", report.benchmark_ms,
                     report.rng_ok ? "PASS" : "FAIL");
        } else {
            lv_label_set_text(status, "Crypto test did not complete");
        }
        app_workers_clear(&result, sizeof(result));
    } else if (app_workers_pending(APP_WORK_KDF_DIAGNOSTIC)) {
        return;
    } else {
        lv_label_set_text(status, "Crypto test cancelled");
    }
    pending = false;
    lv_obj_clear_state(button, LV_STATE_DISABLED);
}
