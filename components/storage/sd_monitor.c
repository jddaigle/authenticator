#include "storage.h"

#include <inttypes.h>
#include <string.h>
#include "app_controller.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "sd_presence.h"
#include "sd_volume.h"

static const char *TAG = "sd_monitor";
static storage_sd_snapshot_t display = {
    .state = STORAGE_SD_CHECKING,
    .write = ESP_ERR_NOT_FINISHED,
    .read = ESP_ERR_NOT_FINISHED,
    .cleanup = ESP_ERR_NOT_FINISHED,
};
static sd_presence_t presence;
static uint64_t next_poll_ms;
static bool reinitialize;
static bool refresh_requested;
static struct {
    uint64_t attachment;
    app_epoch_t epoch;
    bool vault;
    bool started;
} test;

static uint64_t time_ms(void)
{
    return (uint64_t)esp_timer_get_time() / 1000;
}

static void dispatch_mount(app_event_kind_t kind, uint64_t attachment)
{
    const app_controller_work_t work = {
        .effect = APP_EFFECT_MOUNT,
        .handler = sd_volume_classify,
        .input = &attachment,
        .input_size = sizeof(attachment),
    };
    app_controller_dispatch((app_event_t){.kind = kind}, &work);
}

static void lose_card(uint64_t now, const char *reason)
{
    const uint64_t elapsed = now - presence.checked_at_ms;
    sd_presence_observe(&presence, 0, now);
    app_controller_dispatch((app_event_t){.kind = APP_EVENT_CARD_REMOVED}, NULL);
    ESP_LOGW(TAG, "Card session invalidated (%s), %" PRIu64 " ms since last status", reason, elapsed);
    display = (storage_sd_snapshot_t){
        .state = STORAGE_SD_REMOVED,
        .error = ESP_ERR_NOT_FOUND,
        .write = ESP_ERR_NOT_FINISHED,
        .read = ESP_ERR_NOT_FINISHED,
        .cleanup = ESP_ERR_NOT_FINISHED,
    };
    next_poll_ms = now + SD_ABSENT_POLL_MS;
}

static void apply_observation(sd_volume_result_t observation, uint64_t now)
{
    const uint64_t attachment = observation.snapshot.attachment;
    if (attachment == 0 && presence.attachment != 0) {
        lose_card(now, "no response");
        return;
    }

    sd_presence_event_t change = sd_presence_observe(&presence, attachment, observation.checked_at_ms);
    if (display.state != STORAGE_SD_REMOVED || observation.snapshot.state != STORAGE_SD_NO_RESPONSE) {
        display = observation.snapshot;
    }
    if (change == SD_PRESENCE_INSERTED || change == SD_PRESENCE_REPLACED) {
        ESP_LOGI(TAG, "Card attached, filesystem state %d", (int)display.state);
        dispatch_mount(change == SD_PRESENCE_REPLACED ? APP_EVENT_CARD_REPLACED : APP_EVENT_CARD_INSERTED,
                       attachment);
    }
}

static void consume_classification(uint64_t now)
{
    if (app_controller_session()->state != APP_STATE_MOUNTING) return;
    app_work_result_t work;
    if (!app_controller_poll(APP_WORK_STORAGE_READ, &work)) {
        return;
    }

    app_event_kind_t kind = APP_EVENT_MOUNT_FAILED;
    uint64_t retry_delay = 0;
    if (work.size == sizeof(sd_volume_result_t)) {
        sd_volume_result_t result;
        memcpy(&result, work.bytes, sizeof(result));
        if (result.snapshot.attachment == 0 && presence.attachment != 0) {
            lose_card(now, "classification lost contact");
            app_workers_clear(&work, sizeof(work));
            return;
        }
        if (result.snapshot.attachment == presence.attachment &&
            result.snapshot.state == STORAGE_SD_READY && result.snapshot.error == ESP_OK) {
            display = result.snapshot;
            if (result.snapshot.collection == STORAGE_COLLECTION_EMPTY) {
                kind = APP_EVENT_MOUNT_EMPTY;
            } else if (result.snapshot.collection == STORAGE_COLLECTION_ARTIFACTS) {
                const storage_sd_snapshot_t *card = &result.snapshot;
                bool needs_review = card->legacy_artifact ||
                    card->artifacts[VAULT_FILE_CURRENT] != VAULT_ARTIFACT_UNVERIFIED ||
                    card->artifacts[VAULT_FILE_TEMP] != VAULT_ARTIFACT_ABSENT;
                if (needs_review) kind = APP_EVENT_MOUNT_CORRUPT;
                else if (result.classification_ok) {
                    kind = result.device_registered ? APP_EVENT_MOUNT_REGISTERED : APP_EVENT_MOUNT_UNREGISTERED;
                    retry_delay = result.retry_delay_ms;
                }
            }
        }
    }

    const app_event_t event = {
        .kind = kind,
        .retry_delay_ms = retry_delay,
        .epoch = {.card = work.card_epoch, .session = work.session_epoch, .view = work.view_epoch},
    };
    app_controller_dispatch(event, NULL);
    app_workers_clear(&work, sizeof(work));
}

static bool request_work(app_work_kind_t kind, bool refresh, bool vault_test)
{
    const sd_volume_request_t request = {
        .attachment = presence.attachment,
        .reinitialize = reinitialize,
        .refresh = refresh,
        .vault_test = vault_test,
    };
    if (!app_workers_submit(kind, sd_volume_service, &request, sizeof(request))) {
        return false;
    }
    if (kind == APP_WORK_STORAGE_DIAGNOSTIC_READ) {
        reinitialize = false;
    }
    return true;
}

void storage_sd_update(void)
{
    uint64_t checked_at;
    if (sd_volume_health(presence.attachment, &checked_at) && checked_at > presence.checked_at_ms)
        presence.checked_at_ms = checked_at;
    const uint64_t now = time_ms();
    if (sd_presence_expired(&presence, now)) {
        reinitialize = true;
        lose_card(now, "health deadline expired");
    }
    consume_classification(now);

    app_work_result_t work;
    if (app_workers_poll(APP_WORK_STORAGE_DIAGNOSTIC_READ, &work)) {
        if (work.size == sizeof(sd_volume_result_t)) {
            sd_volume_result_t result;
            memcpy(&result, work.bytes, sizeof(result));
            // Sample after polling so a just-completed worker never appears to
            // have returned a timestamp from the future.
            const uint64_t observed_at = time_ms();
            if (result.snapshot.attachment == 0 ||
                observed_at - result.checked_at_ms < SD_HEALTH_DEADLINE_MS) {
                apply_observation(result, observed_at);
                if (work.kind == APP_WORK_STORAGE_DIAGNOSTIC_WRITE && result.snapshot.attachment != 0) {
                    ESP_LOGI(TAG, "Card test write=%s read=%s cleanup=%s",
                             esp_err_to_name(display.write), esp_err_to_name(display.read),
                             esp_err_to_name(display.cleanup));
                }
            } else {
                reinitialize = true;
            }
        }
        if (work.kind == APP_WORK_STORAGE_DIAGNOSTIC_WRITE) {
            test.attachment = 0;
            display.vault_test_running = false;
        }
        app_workers_clear(&work, sizeof(work));
    }

    if (test.attachment) {
        if (test.attachment != presence.attachment ||
            !app_epoch_equal(test.epoch, app_controller_session()->epoch)) {
            test.attachment = 0;
            display.vault_test_running = false;
        } else if (!test.started && request_work(APP_WORK_STORAGE_DIAGNOSTIC_WRITE, false, test.vault)) {
            test.started = true;
            if (test.vault) {
                display.vault_test_running = true;
                display.vault_test_done = false;
            }
        }
    }

    if ((refresh_requested || now >= next_poll_ms) &&
        request_work(APP_WORK_STORAGE_DIAGNOSTIC_READ, refresh_requested, false)) {
        refresh_requested = false;
        next_poll_ms = now + (presence.attachment ? SD_PRESENT_POLL_MS : SD_ABSENT_POLL_MS);
    }
}

storage_sd_snapshot_t storage_sd_snapshot(void)
{
    storage_sd_snapshot_t snapshot = display;
    snapshot.busy = app_workers_pending(APP_WORK_STORAGE_DIAGNOSTIC_READ) ||
                    app_workers_pending(APP_WORK_STORAGE_READ);
    return snapshot;
}

bool storage_sd_test_pending(void) { return test.attachment != 0; }

static esp_err_t queue_test(bool vault)
{
    if (display.state != STORAGE_SD_READY || display.error != ESP_OK ||
        display.attachment == 0 || display.attachment != presence.attachment ||
        sd_presence_expired(&presence, time_ms()) || storage_sd_test_pending()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (display.read_only) {
        return ESP_ERR_NOT_ALLOWED;
    }
    if (display.free_bytes == 0) {
        return ESP_ERR_NO_MEM;
    }
    test.attachment = display.attachment;
    test.epoch = app_controller_session()->epoch;
    test.vault = vault;
    test.started = false;
    return ESP_OK;
}

esp_err_t storage_sd_start(bool write_test)
{
    if (write_test) return queue_test(false);
    refresh_requested = true;
    return ESP_OK;
}

esp_err_t storage_vault_test_start(void)
{
    return queue_test(true);
}

void storage_sd_retry_mount(void)
{
    if (presence.attachment && !app_workers_pending(APP_WORK_STORAGE_READ) &&
        !app_workers_pending(APP_WORK_STORAGE_DIAGNOSTIC_READ))
        dispatch_mount(APP_EVENT_RETRY_MOUNT, presence.attachment);
}
