#include "pin_retry.h"
#include "sdkconfig.h"

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "nvs_flash.h"

#ifdef CONFIG_AUTHENTICATOR_TEST_ROOT
static const char *const retry_namespace = "pin_retry_test";
#else
static const char *const retry_namespace = "pin_retry";
#endif

_Static_assert(sizeof(pin_retry_record_t) == 4 + PIN_RETRY_SLOTS * 18, "Retry record layout");
static pin_retry_policy_t policy;
static SemaphoreHandle_t mutex;
static bool available;

static uint64_t time_ms(void)
{
    return (uint64_t)esp_timer_get_time() / 1000;
}

bool pin_retry_init(void)
{
    mutex = xSemaphoreCreateMutex();
    if (!mutex || nvs_flash_init() != ESP_OK) return false;
    nvs_handle_t handle;
    if (nvs_open(retry_namespace, NVS_READWRITE, &handle) != ESP_OK) return false;
    pin_retry_record_t record;
    size_t length = sizeof(record);
    esp_err_t err = nvs_get_blob(handle, "policy", &record, &length);
    nvs_close(handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        pin_retry_new(&policy);
        available = true;
    } else if (err == ESP_OK && length == sizeof(record)) {
        available = pin_retry_load(&policy, &record, time_ms());
    }
    return available;
}

static bool persist(void)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(retry_namespace, NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        err = nvs_set_blob(handle, "policy", &policy.record, sizeof(policy.record));
        if (err == ESP_OK) err = nvs_commit(handle);
        nvs_close(handle);
    }
    if (err != ESP_OK) available = false;
    return available;
}

bool pin_retry_wait(const uint8_t *id, uint64_t *remaining_ms)
{
    if (!mutex || !id || !remaining_ms) return false;
    xSemaphoreTake(mutex, portMAX_DELAY);
    bool ok = available;
    if (ok) *remaining_ms = pin_retry_remaining(&policy, id, time_ms());
    xSemaphoreGive(mutex);
    return ok;
}

bool pin_retry_start_attempt(const uint8_t *id, uint64_t *remaining_ms)
{
    if (!mutex || !id || !remaining_ms) return false;
    xSemaphoreTake(mutex, portMAX_DELAY);
    uint64_t now = time_ms();
    bool ok = available;
    *remaining_ms = 0;
    if (ok) {
        *remaining_ms = pin_retry_remaining(&policy, id, now);
        if (!*remaining_ms) {
            ok = pin_retry_charge(&policy, id, now) && persist();
        }
    }
    xSemaphoreGive(mutex);
    return ok;
}

bool pin_retry_success(const uint8_t *id)
{
    if (!mutex || !id) return false;
    xSemaphoreTake(mutex, portMAX_DELAY);
    bool ok = available;
    if (ok) {
        pin_retry_clear_success(&policy, id);
        ok = persist();
    }
    xSemaphoreGive(mutex);
    return ok;
}
