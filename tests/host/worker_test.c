#include "app_workers.h"
#include "freertos_shim.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

enum { TEST_TIMEOUT_MS = 2000 };
static atomic_bool write_started;
static atomic_bool release_write;
static atomic_uint physical_writes;

static uint64_t monotonic_ms(void)
{
    struct timespec timestamp;
    assert(clock_gettime(CLOCK_MONOTONIC, &timestamp) == 0);
    return (uint64_t)timestamp.tv_sec * 1000 + (uint64_t)timestamp.tv_nsec / 1000000;
}

static void wait_step(uint64_t deadline)
{
    assert(monotonic_ms() < deadline);
    const struct timespec quantum = {.tv_nsec = 1000000};
    nanosleep(&quantum, NULL);
}

static app_work_result_t wait_result(app_work_kind_t kind)
{
    app_work_result_t result;
    uint64_t deadline = monotonic_ms() + TEST_TIMEOUT_MS;
    while (!app_workers_poll(kind, &result)) {
        wait_step(deadline);
    }
    return result;
}

static void echo(const app_work_job_t *job, app_work_result_t *result)
{
    memcpy(result->bytes, job->bytes, job->size);
    result->size = job->size;
}

static void simulated_write(const app_work_job_t *job, app_work_result_t *result)
{
    atomic_store(&write_started, true);
    uint64_t deadline = monotonic_ms() + TEST_TIMEOUT_MS;
    while (!atomic_load(&release_write)) {
        wait_step(deadline);
    }
    // Emulate a handler re-checking the job before touching mounted media.
    if (app_workers_job_is_current(job)) {
        atomic_fetch_add(&physical_writes, 1);
    }
    echo(job, result);
}

static void assert_no_write(const app_work_job_t *job, app_work_result_t *result)
{
    (void)job;
    (void)result;
    assert(!"invalidated queued writes must never execute");
}

static void oversized_result(const app_work_job_t *job, app_work_result_t *result)
{
    (void)job;
    result->size = sizeof(result->bytes) + 1;
}

static void test_bounded_input_and_publication(void)
{
    test_freertos_pause_notifications(true);
    app_workers_set_epochs(1, 1, 1);
    uint8_t input[APP_WORK_BYTES];
    memset(input, 0xa5, sizeof(input));
    assert(!app_workers_submit(APP_WORK_CAMERA, echo, input, sizeof(input) + 1));
    assert(!app_workers_submit(APP_WORK_CAMERA, echo, NULL, 1));
    assert(!app_workers_submit(APP_WORK_CAMERA, NULL, input, sizeof(input)));
    assert(app_workers_submit(APP_WORK_CAMERA, echo, input, sizeof(input)));
    assert(!app_workers_submit(APP_WORK_CAMERA, echo, input, sizeof(input)));
    memset(input, 0, sizeof(input));

    test_freertos_pause_notifications(false);
    // An unread result must retain exclusive use of its lane.
    assert(!app_workers_submit(APP_WORK_CAMERA, echo, NULL, 0));
    app_work_result_t result = wait_result(APP_WORK_CAMERA);
    assert(result.kind == APP_WORK_CAMERA && result.size == sizeof(input));
    assert(result.card_epoch == 1 && result.session_epoch == 1 && result.view_epoch == 1);
    for (size_t i = 0; i < result.size; ++i) {
        assert(result.bytes[i] == 0xa5);
    }
    app_workers_clear(&result, sizeof(result));
    for (size_t i = 0; i < sizeof(result); ++i) {
        assert(((const unsigned char *)&result)[i] == 0);
    }

    assert(app_workers_submit(APP_WORK_CAMERA, oversized_result, NULL, 0));
    result = wait_result(APP_WORK_CAMERA);
    assert(result.kind == APP_WORK_CAMERA && result.size == 0);
    for (size_t i = 0; i < sizeof(result.bytes); ++i) {
        assert(result.bytes[i] == 0);
    }
}

static void test_card_swap_discards_queued_write(void)
{
    test_freertos_pause_notifications(true);
    app_workers_set_epochs(2, 2, 2);
    assert(app_workers_submit(APP_WORK_STORAGE_WRITE, assert_no_write, NULL, 0));
    assert(!app_workers_submit(APP_WORK_STORAGE_READ, echo, NULL, 0));
    app_workers_set_epochs(3, 3, 3);
    assert(!app_workers_pending(APP_WORK_STORAGE_WRITE));

    const uint8_t marker = 7;
    assert(app_workers_submit(APP_WORK_STORAGE_READ, echo, &marker, sizeof(marker)));
    test_freertos_pause_notifications(false);
    // Both operation kinds refer to the same serialized storage lane.
    app_work_result_t result = wait_result(APP_WORK_STORAGE_WRITE);
    assert(result.kind == APP_WORK_STORAGE_READ && result.card_epoch == 3);
    assert(result.size == sizeof(marker) && result.bytes[0] == marker);
}

static void test_active_write_guard_and_other_lanes(void)
{
    app_workers_set_epochs(4, 4, 4);
    const uint8_t marker = 42;
    assert(app_workers_submit(APP_WORK_STORAGE_WRITE, simulated_write, &marker, sizeof(marker)));
    uint64_t deadline = monotonic_ms() + TEST_TIMEOUT_MS;
    while (!atomic_load(&write_started)) {
        wait_step(deadline);
    }
    assert(!app_workers_submit(APP_WORK_STORAGE_READ, echo, NULL, 0));

    // A slow SD operation leaves both the caller and other lanes responsive.
    assert(app_workers_submit(APP_WORK_CAMERA, echo, &marker, sizeof(marker)));
    assert(app_workers_submit(APP_WORK_KDF, echo, &marker, sizeof(marker)));
    assert(wait_result(APP_WORK_CAMERA).bytes[0] == marker);
    assert(wait_result(APP_WORK_KDF).bytes[0] == marker);

    app_workers_set_epochs(5, 5, 5);
    assert(!app_workers_submit(APP_WORK_STORAGE_WRITE, echo, NULL, 0));
    atomic_store(&release_write, true);

    app_work_result_t result;
    deadline = monotonic_ms() + TEST_TIMEOUT_MS;
    while (app_workers_pending(APP_WORK_STORAGE_WRITE)) {
        assert(!app_workers_poll(APP_WORK_STORAGE_WRITE, &result));
        wait_step(deadline);
    }
    assert(atomic_load(&physical_writes) == 0);
    assert(!app_workers_poll(APP_WORK_STORAGE_READ, &result));
    assert(app_workers_submit(APP_WORK_STORAGE_WRITE, simulated_write, &marker, sizeof(marker)));
    assert(wait_result(APP_WORK_STORAGE_WRITE).card_epoch == 5);
    assert(atomic_load(&physical_writes) == 1);
}

static void test_navigation_and_session_invalidation(void)
{
    const uint8_t marker = 17;
    test_freertos_pause_notifications(true);
    app_workers_set_epochs(6, 7, 8);
    assert(app_workers_submit(APP_WORK_CAMERA, assert_no_write, NULL, 0));
    app_workers_set_epochs(6, 7, 9);
    assert(!app_workers_pending(APP_WORK_CAMERA));
    assert(app_workers_submit(APP_WORK_KDF, assert_no_write, NULL, 0));
    app_workers_set_epochs(6, 8, 9);
    assert(!app_workers_pending(APP_WORK_KDF));
    assert(app_workers_submit(APP_WORK_CAMERA, echo, &marker, sizeof(marker)));
    test_freertos_pause_notifications(false);
    app_work_result_t result = wait_result(APP_WORK_CAMERA);
    assert(result.card_epoch == 6 && result.session_epoch == 8 && result.view_epoch == 9);
    assert(result.bytes[0] == marker);
}

static void test_diagnostic_storage_result_ownership(void)
{
    const app_work_kind_t pairs[][2] = {
        {APP_WORK_STORAGE_DIAGNOSTIC_READ, APP_WORK_STORAGE_READ},
        {APP_WORK_STORAGE_WRITE, APP_WORK_STORAGE_DIAGNOSTIC_WRITE},
        {APP_WORK_KDF_DIAGNOSTIC, APP_WORK_KDF},
    };
    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); ++i) {
        app_work_kind_t owner = pairs[i][0];
        app_work_kind_t other = pairs[i][1];
        app_workers_set_epochs(7 + i, 8, 9);
        test_freertos_pause_notifications(true);
        const uint8_t marker = 98;
        assert(app_workers_submit(owner, echo, &marker, sizeof(marker)));
        assert(app_workers_pending(owner));
        assert(!app_workers_pending(other));
        assert(!app_workers_submit(other, echo, NULL, 0));
        test_freertos_pause_notifications(false);
        app_work_result_t result;
        uint64_t deadline = monotonic_ms() + TEST_TIMEOUT_MS;
        while (!test_freertos_is_idle()) {
            wait_step(deadline);
        }
        assert(app_workers_pending(owner));
        assert(!app_workers_pending(other));
        assert(!app_workers_poll(other, &result));
        assert(!app_workers_submit(other, echo, NULL, 0));
        assert(app_workers_poll(owner, &result));
        assert(result.kind == owner && result.size == sizeof(marker));
        assert(result.bytes[0] == marker);
    }
}

int main(void)
{
    assert(!app_workers_submit(APP_WORK_CAMERA, echo, NULL, 0));
    assert(app_workers_init());
    test_bounded_input_and_publication();
    test_card_swap_discards_queued_write();
    test_active_write_guard_and_other_lanes();
    test_navigation_and_session_invalidation();
    test_diagnostic_storage_result_ownership();
    puts("PASS: worker admission, copied payload, lane serialization, and stale work invalidation");
    return 0;
}
