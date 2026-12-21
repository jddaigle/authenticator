#include "app_controller.h"
#include "esp_timer.h"
#include "freertos_shim.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

typedef struct {
    uint8_t input;
    bool check_invalidation;
    unsigned calls;
    app_work_job_t previous;
} cleanup_context_t;

static int64_t fake_time_us;
static atomic_bool kdf_started;
static atomic_bool kdf_released;

int64_t esp_timer_get_time(void)
{
    return fake_time_us;
}

static uint64_t wall_ms(void)
{
    struct timespec timestamp;
    assert(clock_gettime(CLOCK_MONOTONIC, &timestamp) == 0);
    return (uint64_t)timestamp.tv_sec * 1000 + (uint64_t)timestamp.tv_nsec / 1000000;
}

static void wait_step(uint64_t deadline)
{
    assert(wall_ms() < deadline);
    const struct timespec quantum = {.tv_nsec = 1000000};
    nanosleep(&quantum, NULL);
}

static void wait_until_idle(void)
{
    uint64_t deadline = wall_ms() + 2000;
    while (!test_freertos_is_idle()) {
        wait_step(deadline);
    }
}

static void cleanup(app_effects_t effects, void *argument)
{
    cleanup_context_t *context = argument;
    assert(effects != 0);
    assert((effects & ~(APP_EFFECT_CLEAR_INPUT | APP_EFFECT_CLEAR_SESSION)) == 0);
    if (context->check_invalidation) {
        assert(!app_workers_job_is_current(&context->previous));
        context->check_invalidation = false;
    }
    app_workers_clear(&context->input, sizeof(context->input));
    context->calls++;
}

static void echo(const app_work_job_t *job, app_work_result_t *result)
{
    memcpy(result->bytes, job->bytes, job->size);
    result->size = job->size;
}

static void blocked_kdf(const app_work_job_t *job, app_work_result_t *result)
{
    atomic_store(&kdf_started, true);
    uint64_t deadline = wall_ms() + 2000;
    while (!atomic_load(&kdf_released)) {
        wait_step(deadline);
    }
    assert(!app_workers_job_is_current(job));
    echo(job, result);
}

static void action(app_event_kind_t kind, const app_controller_work_t *work)
{
    fake_time_us += 1000;
    app_controller_dispatch((app_event_t){.kind = kind}, work);
}

static app_work_result_t result_from(app_work_kind_t kind)
{
    wait_until_idle();
    app_work_result_t result;
    assert(app_controller_poll(kind, &result));
    return result;
}

static void accept(app_event_kind_t kind, app_work_result_t *result)
{
    const app_epoch_t epoch = {result->card_epoch, result->session_epoch, result->view_epoch};
    app_controller_dispatch((app_event_t){.kind = kind, .epoch = epoch}, NULL);
    app_workers_clear(result, sizeof(*result));
}

static void expect(app_state_t state)
{
    assert(app_controller_session()->state == state);
}

static void test_mount_and_cleanup_order(cleanup_context_t *context)
{
    expect(APP_STATE_NO_CARD);
    const app_controller_work_t wrong = {.effect = APP_EFFECT_SAVE, .handler = echo};
    action(APP_EVENT_ACCOUNT_SAVE_CONFIRMED, &wrong);
    expect(APP_STATE_NO_CARD);
    action(APP_EVENT_CARD_INSERTED, NULL);
    expect(APP_STATE_STORAGE_ERROR);
    assert(!app_workers_pending(APP_WORK_STORAGE_READ));
    action(APP_EVENT_RETRY_MOUNT, &wrong);
    expect(APP_STATE_STORAGE_ERROR);
    assert(!app_workers_pending(APP_WORK_STORAGE_READ));

    // A replacement starts new mount work after revoking the old work permit
    // and clearing caller input. The request must retain its independent copy.
    app_epoch_t prior_epoch = app_session_epoch(app_controller_session());
    context->previous = (app_work_job_t){
        .card_epoch = prior_epoch.card, .session_epoch = prior_epoch.session,
        .view_epoch = prior_epoch.view,
    };
    assert(app_workers_job_is_current(&context->previous));
    context->check_invalidation = true;
    context->input = 55;
    unsigned previous_calls = context->calls;
    const app_controller_work_t mount = {
        .effect = APP_EFFECT_MOUNT, .handler = echo, .input = &context->input,
        .input_size = sizeof(context->input),
    };
    action(APP_EVENT_CARD_REPLACED, &mount);
    expect(APP_STATE_MOUNTING);
    assert(context->calls > previous_calls);
    assert(!context->check_invalidation && context->input == 0);
    app_work_result_t result = result_from(APP_WORK_STORAGE_READ);
    const app_epoch_t current = app_session_epoch(app_controller_session());
    assert(result.card_epoch == current.card && result.card_epoch != prior_epoch.card);
    assert(result.session_epoch == current.session && result.view_epoch == current.view);
    assert(result.size == 1 && result.bytes[0] == 55);
    accept(APP_EVENT_MOUNT_REGISTERED, &result);
    expect(APP_STATE_LOCKED);
}

static void test_busy_and_automatic_lock(void)
{
    const app_controller_work_t blocked = {
        .effect = APP_EFFECT_VERIFY_UNLOCK_PIN, .handler = blocked_kdf,
    };
    action(APP_EVENT_SUBMIT_LOGIN_PIN, &blocked);
    expect(APP_STATE_UNLOCKING);
    uint64_t deadline = wall_ms() + 2000;
    while (!atomic_load(&kdf_started)) {
        wait_step(deadline);
    }
    action(APP_EVENT_CANCEL, NULL);
    expect(APP_STATE_LOCKED);
    action(APP_EVENT_SUBMIT_LOGIN_PIN, &blocked);
    expect(APP_STATE_STORAGE_ERROR);
    assert(!app_controller_session()->authenticated);
    atomic_store(&kdf_released, true);
    wait_until_idle();
    app_work_result_t result;
    assert(!app_controller_poll(APP_WORK_KDF, &result));

    const app_controller_work_t mount = {.effect = APP_EFFECT_MOUNT, .handler = echo};
    action(APP_EVENT_RETRY_MOUNT, &mount);
    result = result_from(APP_WORK_STORAGE_READ);
    accept(APP_EVENT_MOUNT_REGISTERED, &result);
    action(APP_EVENT_CLOCK_VALID, NULL);
    const app_controller_work_t verify = {
        .effect = APP_EFFECT_VERIFY_UNLOCK_PIN, .handler = echo,
    };
    action(APP_EVENT_SUBMIT_LOGIN_PIN, &verify);
    result = result_from(APP_WORK_KDF);
    accept(APP_EVENT_UNLOCK_VERIFIED, &result);
    expect(APP_STATE_UNLOCKED);
    assert(app_session_can_show_codes(app_controller_session()));

    fake_time_us += 5000;
    app_controller_update(true);
    fake_time_us += (int64_t)APP_SESSION_DEFAULT_IDLE_MS * 1000 - 1000;
    app_controller_update(false);
    expect(APP_STATE_UNLOCKED);
    fake_time_us += 1000;
    app_controller_update(false);
    expect(APP_STATE_LOCKED);
    assert(!app_session_can_show_codes(app_controller_session()));
}

int main(void)
{
    cleanup_context_t context = {0};
    assert(app_controller_init(0, cleanup, &context));
    test_mount_and_cleanup_order(&context);
    test_busy_and_automatic_lock();
    puts("PASS: controller stamps work, invalidates before cleanup, and fails closed on unqueued work");
    return 0;
}
