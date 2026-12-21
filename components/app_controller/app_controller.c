#include "app_controller.h"
#include "esp_timer.h"
#include <string.h>

static app_session_t session;
static app_controller_cleanup_t cleanup_handler;
static void *cleanup_context;
static bool initialized;

static uint64_t monotonic_ms(void)
{
    return (uint64_t)esp_timer_get_time() / 1000;
}

static void apply_effects(app_epoch_t previous, app_effects_t effects)
{
    app_epoch_t current = app_session_epoch(&session);
    if (!app_epoch_equal(previous, current) || (effects & APP_EFFECT_CANCEL_WORK) != 0) {
        app_workers_set_epochs(current.card, current.session, current.view);
    }
    const app_effects_t clearing = effects & (APP_EFFECT_CLEAR_INPUT | APP_EFFECT_CLEAR_SESSION);
    if (clearing != 0 && cleanup_handler != NULL) {
        cleanup_handler(clearing, cleanup_context);
    }
}

static bool submit(app_effects_t effect, const app_controller_work_t *work)
{
    if (work == NULL || work->effect != effect) {
        return false;
    }

    app_work_kind_t kind;
    switch (effect) {
    case APP_EFFECT_MOUNT:
    case APP_EFFECT_VERIFY_BACKUP:
        kind = APP_WORK_STORAGE_READ;
        break;
    case APP_EFFECT_SCAN_RECOVERY:
    case APP_EFFECT_SCAN_ACCOUNT:
        kind = APP_WORK_CAMERA;
        break;
    case APP_EFFECT_PREPARE_COLLECTION:
    case APP_EFFECT_VERIFY_UNLOCK_PIN:
    case APP_EFFECT_VERIFY_RECOVERY:
    case APP_EFFECT_VERIFY_CURRENT_PIN:
        kind = APP_WORK_KDF;
        break;
    case APP_EFFECT_SAVE:
        if (!app_session_can_write(&session, app_session_epoch(&session))) {
            return false;
        }
        kind = APP_WORK_STORAGE_WRITE;
        break;
    default:
        return false;
    }

    return app_workers_submit(kind, work->handler, work->input, work->input_size);
}

bool app_controller_init(uint64_t idle_timeout_ms, app_controller_cleanup_t cleanup, void *context)
{
    if (initialized || !app_workers_init()) {
        return false;
    }
    app_session_init(&session, idle_timeout_ms);
    cleanup_handler = cleanup;
    cleanup_context = context;
    app_epoch_t epoch = app_session_epoch(&session);
    app_workers_set_epochs(epoch.card, epoch.session, epoch.view);
    initialized = true;
    app_controller_dispatch((app_event_t){.kind = APP_EVENT_BOOT_READY}, NULL);
    return true;
}

const app_session_t *app_controller_session(void)
{
    return &session;
}

void app_controller_dispatch(app_event_t event, const app_controller_work_t *work)
{
    if (!initialized) {
        return;
    }
    const uint64_t now = monotonic_ms();
    app_epoch_t previous = app_session_epoch(&session);
    app_effects_t effects = app_session_dispatch(&session, event, now);
    const app_effects_t start = effects & APP_EFFECT_START_WORK;
    uint8_t input[APP_WORK_BYTES];
    app_controller_work_t prepared = {0};
    if (start != 0 && work != NULL && work->effect == start &&
        work->input_size <= sizeof(input) && (work->input != NULL || work->input_size == 0)) {
        prepared = *work;
        prepared.input = NULL;
        if (work->input_size != 0) {
            memcpy(input, work->input, work->input_size);
            prepared.input = input;
        }
    }
    apply_effects(previous, effects);

    if (start == 0) {
        return;
    }
    bool queued = submit(start, &prepared);
    app_workers_clear(input, prepared.input_size);
    if (!queued) {
        previous = app_session_epoch(&session);
        effects = app_session_dispatch(&session,
                    (app_event_t){.kind = APP_EVENT_WORK_REJECTED, .epoch = previous}, now);
        apply_effects(previous, effects);
    }
}

void app_controller_update(bool user_active)
{
    const app_event_kind_t kind = user_active ? APP_EVENT_ACTIVITY : APP_EVENT_TICK;
    app_controller_dispatch((app_event_t){.kind = kind}, NULL);
}

bool app_controller_poll(app_work_kind_t lane, app_work_result_t *result)
{
    return initialized &&
           lane != APP_WORK_STORAGE_DIAGNOSTIC_READ &&
           lane != APP_WORK_STORAGE_DIAGNOSTIC_WRITE &&
           lane != APP_WORK_KDF_DIAGNOSTIC &&
           app_workers_poll(lane, result);
}
