#include "app_session.h"

#include <assert.h>
#include <stddef.h>
#include <stdio.h>

typedef struct {
    app_session_t session;
    uint64_t now_ms;
} fixture_t;

static app_effects_t dispatch(fixture_t *test, app_event_t event)
{
    return app_session_dispatch(&test->session, event, ++test->now_ms);
}

static app_effects_t action(fixture_t *test, app_event_kind_t kind)
{
    return dispatch(test, (app_event_t){.kind = kind});
}

static app_effects_t worker_result(fixture_t *test, app_event_kind_t kind)
{
    return dispatch(test, (app_event_t){
        .kind = kind,
        .epoch = app_session_epoch(&test->session),
    });
}

static void expect(fixture_t *test, app_state_t state)
{
    if (test->session.state != state) {
        fprintf(stderr, "Expected state %d, got %d\n", state, test->session.state);
        assert(test->session.state == state);
    }
}

static void expect_no_access(fixture_t *test)
{
    assert(!app_session_can_show_codes(&test->session));
    assert(!app_session_can_write(&test->session, app_session_epoch(&test->session)));
    assert(!test->session.authenticated);
}

static void boot_and_mount(fixture_t *test, app_event_kind_t mount_result)
{
    action(test, APP_EVENT_BOOT_READY);
    expect(test, APP_STATE_NO_CARD);
    assert(action(test, APP_EVENT_CARD_INSERTED) & APP_EFFECT_MOUNT);
    expect(test, APP_STATE_MOUNTING);
    worker_result(test, mount_result);
}

static void login(fixture_t *test, bool clock_trusted)
{
    boot_and_mount(test, APP_EVENT_MOUNT_REGISTERED);
    expect(test, APP_STATE_LOCKED);
    if (clock_trusted) {
        action(test, APP_EVENT_CLOCK_VALID);
        expect(test, APP_STATE_LOCKED);
    }
    assert(action(test, APP_EVENT_SUBMIT_LOGIN_PIN) & APP_EFFECT_VERIFY_UNLOCK_PIN);
    expect(test, APP_STATE_UNLOCKING);
    worker_result(test, APP_EVENT_UNLOCK_VERIFIED);
    assert(test->session.authenticated);
    expect(test, clock_trusted ? APP_STATE_UNLOCKED : APP_STATE_CLOCK_INVALID);
}

static void test_collection_setup_and_write_permission(void)
{
    fixture_t test = {0};
    app_session_init(&test.session, 0);
    assert(test.session.idle_timeout_ms == UINT64_C(43200000));
    expect(&test, APP_STATE_BOOT);
    action(&test, APP_EVENT_START_SETUP);
    expect_no_access(&test);

    boot_and_mount(&test, APP_EVENT_MOUNT_EMPTY);
    expect(&test, APP_STATE_NEW_COLLECTION);
    worker_result(&test, APP_EVENT_UNLOCK_VERIFIED);
    action(&test, APP_EVENT_RECOVERY_ACKNOWLEDGED);
    expect_no_access(&test);
    expect(&test, APP_STATE_NEW_COLLECTION);

    action(&test, APP_EVENT_START_SETUP);
    expect(&test, APP_STATE_CREATE_PIN);
    assert(test.session.pin_context == APP_PIN_NEW_COLLECTION);
    action(&test, APP_EVENT_PIN_ENTERED);
    expect(&test, APP_STATE_CONFIRM_PIN);
    action(&test, APP_EVENT_PIN_MISMATCH);
    expect(&test, APP_STATE_PIN_MISMATCH);
    action(&test, APP_EVENT_RETRY_PIN);
    expect(&test, APP_STATE_CREATE_PIN);
    action(&test, APP_EVENT_PIN_ENTERED);
    assert(action(&test, APP_EVENT_PIN_CONFIRMED) & APP_EFFECT_PREPARE_COLLECTION);
    expect(&test, APP_STATE_PREPARING_COLLECTION);
    worker_result(&test, APP_EVENT_COLLECTION_PREPARED);
    expect(&test, APP_STATE_SHOW_RECOVERY_ONCE);

    app_epoch_t before_confirmation = app_session_epoch(&test.session);
    expect_no_access(&test);
    assert(action(&test, APP_EVENT_RECOVERY_ACKNOWLEDGED) & APP_EFFECT_SAVE);
    expect(&test, APP_STATE_SAVING);
    assert(test.session.pending_write == APP_WRITE_CREATE_COLLECTION);
    assert(!app_session_can_write(&test.session, before_confirmation));
    app_epoch_t save = app_session_epoch(&test.session);
    assert(app_session_can_write(&test.session, save));
    dispatch(&test, (app_event_t){.kind = APP_EVENT_SAVE_VERIFIED, .epoch = before_confirmation});
    expect(&test, APP_STATE_SAVING);
    assert(!test.session.authenticated);
    worker_result(&test, APP_EVENT_SAVE_VERIFIED);
    expect(&test, APP_STATE_CLOCK_INVALID);
    assert(test.session.authenticated);
    assert(test.session.media == APP_MEDIA_REGISTERED);
    assert(test.session.pin_context == APP_PIN_NONE);
    assert(!app_session_can_write(&test.session, save));
    action(&test, APP_EVENT_CLOCK_VALID);
    expect(&test, APP_STATE_UNLOCKED);
    assert(app_session_can_show_codes(&test.session));
}

static void test_retry_clock_and_auto_lock(void)
{
    fixture_t test = {0};
    app_session_init(&test.session, 0);
    boot_and_mount(&test, APP_EVENT_MOUNT_REGISTERED);
    assert(action(&test, APP_EVENT_SUBMIT_LOGIN_PIN) & APP_EFFECT_VERIFY_UNLOCK_PIN);
    uint64_t wait = 30000;
    dispatch(&test, (app_event_t){
        .kind = APP_EVENT_UNLOCK_WRONG_PIN,
        .epoch = app_session_epoch(&test.session),
        .retry_delay_ms = wait,
    });
    expect(&test, APP_STATE_RETRY_DELAY);
    uint64_t due = test.session.retry_since_ms + wait;

    action(&test, APP_EVENT_CLOCK_VALID);
    action(&test, APP_EVENT_CLOCK_INVALID);
    action(&test, APP_EVENT_SUBMIT_LOGIN_PIN);
    expect(&test, APP_STATE_RETRY_DELAY);
    expect_no_access(&test);

    test.now_ms = due - 2;
    action(&test, APP_EVENT_TICK);
    expect(&test, APP_STATE_RETRY_DELAY);
    action(&test, APP_EVENT_TICK);
    expect(&test, APP_STATE_LOCKED);

    action(&test, APP_EVENT_SUBMIT_LOGIN_PIN);
    worker_result(&test, APP_EVENT_UNLOCK_VERIFIED);
    expect(&test, APP_STATE_CLOCK_INVALID);
    assert(!app_session_can_show_codes(&test.session));

    action(&test, APP_EVENT_CLOCK_VALID);
    expect(&test, APP_STATE_UNLOCKED);
    assert(app_session_can_show_codes(&test.session));
    action(&test, APP_EVENT_ACTIVITY);
    due = test.session.last_activity_ms + APP_SESSION_DEFAULT_IDLE_MS;

    test.now_ms = due - 3;
    action(&test, APP_EVENT_CLOCK_INVALID);
    expect(&test, APP_STATE_CLOCK_INVALID);
    action(&test, APP_EVENT_CLOCK_VALID);
    assert(app_session_can_show_codes(&test.session));
    app_effects_t lock = action(&test, APP_EVENT_TICK);
    expect(&test, APP_STATE_LOCKED);
    expect_no_access(&test);
    assert(lock & APP_EFFECT_CANCEL_WORK);
    assert(lock & APP_EFFECT_CLEAR_INPUT);
    assert(lock & APP_EFFECT_CLEAR_SESSION);
}

static void test_restored_retry_and_completion_at_idle_deadline(void)
{
    fixture_t test = {0};
    app_session_init(&test.session, 1000);
    action(&test, APP_EVENT_BOOT_READY);
    assert(action(&test, APP_EVENT_CARD_INSERTED) & APP_EFFECT_MOUNT);
    dispatch(&test, (app_event_t){
        .kind = APP_EVENT_MOUNT_REGISTERED,
        .epoch = app_session_epoch(&test.session),
        .retry_delay_ms = 30000,
    });
    expect(&test, APP_STATE_RETRY_DELAY);
    action(&test, APP_EVENT_LOCK);
    action(&test, APP_EVENT_SUBMIT_LOGIN_PIN);
    expect(&test, APP_STATE_RETRY_DELAY);

    test.now_ms = test.session.retry_since_ms + test.session.retry_delay_ms - 1;
    action(&test, APP_EVENT_TICK);
    expect(&test, APP_STATE_LOCKED);
    action(&test, APP_EVENT_CLOCK_VALID);
    action(&test, APP_EVENT_SUBMIT_LOGIN_PIN);
    expect(&test, APP_STATE_UNLOCKING);
    test.now_ms = test.session.last_activity_ms + test.session.idle_timeout_ms - 1;
    app_effects_t expired = worker_result(&test, APP_EVENT_UNLOCK_VERIFIED);
    assert(expired & APP_EFFECT_CLEAR_SESSION);
    expect(&test, APP_STATE_LOCKED);
    expect_no_access(&test);
}

static void test_recovery_and_pin_change(void)
{
    fixture_t test = {0};
    app_session_init(&test.session, 0);
    boot_and_mount(&test, APP_EVENT_MOUNT_UNREGISTERED);
    expect(&test, APP_STATE_RECOVERY_REQUIRED);
    assert(!action(&test, APP_EVENT_SUBMIT_LOGIN_PIN));
    expect_no_access(&test);

    action(&test, APP_EVENT_CLOCK_VALID);
    assert(action(&test, APP_EVENT_START_RECOVERY_SCAN) & APP_EFFECT_SCAN_RECOVERY);
    expect(&test, APP_STATE_RECOVERY_SCAN);
    worker_result(&test, APP_EVENT_RECOVERY_QR_ACCEPTED);
    expect(&test, APP_STATE_RECOVERY_MANUAL);
    expect_no_access(&test);
    assert(action(&test, APP_EVENT_SUBMIT_RECOVERY_KEY) & APP_EFFECT_VERIFY_RECOVERY);
    expect(&test, APP_STATE_RECOVERING);
    worker_result(&test, APP_EVENT_RECOVERY_VERIFIED);
    expect(&test, APP_STATE_CREATE_PIN);
    assert(test.session.pin_context == APP_PIN_RECOVER_DEVICE);
    expect_no_access(&test);
    action(&test, APP_EVENT_PIN_ENTERED);
    assert(action(&test, APP_EVENT_PIN_CONFIRMED) & APP_EFFECT_SAVE);
    expect(&test, APP_STATE_SAVING);
    assert(test.session.pending_write == APP_WRITE_REGISTER_RECOVERED_DEVICE);
    assert(!test.session.authenticated);
    worker_result(&test, APP_EVENT_SAVE_VERIFIED);
    expect(&test, APP_STATE_UNLOCKED);
    assert(test.session.authenticated);

    action(&test, APP_EVENT_OPEN_SETTINGS);
    action(&test, APP_EVENT_OPEN_DEVICE_ACCESS);
    action(&test, APP_EVENT_START_PIN_CHANGE);
    expect(&test, APP_STATE_VERIFY_CURRENT_PIN);
    assert(action(&test, APP_EVENT_SUBMIT_CURRENT_PIN) & APP_EFFECT_VERIFY_CURRENT_PIN);
    expect(&test, APP_STATE_VERIFYING_CURRENT_PIN);
    worker_result(&test, APP_EVENT_CURRENT_PIN_VERIFIED);
    expect(&test, APP_STATE_CREATE_PIN);
    assert(test.session.pin_context == APP_PIN_CHANGE);
    action(&test, APP_EVENT_PIN_ENTERED);
    assert(action(&test, APP_EVENT_PIN_CONFIRMED) & APP_EFFECT_SAVE);
    expect(&test, APP_STATE_SAVING);
    assert(test.session.pending_write == APP_WRITE_CHANGE_PIN);
    worker_result(&test, APP_EVENT_SAVE_VERIFIED);
    assert(test.session.authenticated);
    assert(test.session.pin_context == APP_PIN_NONE);
    assert(test.session.pending_write == APP_WRITE_NONE);
}

static void test_card_replacement_and_stale_results(void)
{
    fixture_t test = {0};
    app_session_init(&test.session, 0);
    login(&test, true);
    action(&test, APP_EVENT_START_ACCOUNT_MANUAL);
    action(&test, APP_EVENT_ACCOUNT_MANUAL_ACCEPTED);
    expect(&test, APP_STATE_CONFIRM_ACCOUNT);
    assert(action(&test, APP_EVENT_ACCOUNT_SAVE_CONFIRMED) & APP_EFFECT_SAVE);
    app_epoch_t first_card = app_session_epoch(&test.session);
    assert(app_session_can_write(&test.session, first_card));
    app_effects_t swap = action(&test, APP_EVENT_CARD_REPLACED);
    expect(&test, APP_STATE_MOUNTING);
    expect_no_access(&test);
    assert(swap & APP_EFFECT_CANCEL_WORK);
    assert(swap & APP_EFFECT_CLEAR_SESSION);
    assert(swap & APP_EFFECT_MOUNT);
    assert(app_session_epoch(&test.session).card != first_card.card);
    dispatch(&test, (app_event_t){.kind = APP_EVENT_SAVE_VERIFIED, .epoch = first_card});
    expect(&test, APP_STATE_MOUNTING);

    app_epoch_t mount = app_session_epoch(&test.session);
    action(&test, APP_EVENT_CARD_REMOVED);
    dispatch(&test, (app_event_t){.kind = APP_EVENT_MOUNT_REGISTERED, .epoch = mount});
    expect(&test, APP_STATE_NO_CARD);
    expect_no_access(&test);
    action(&test, APP_EVENT_CARD_INSERTED);
    dispatch(&test, (app_event_t){.kind = APP_EVENT_MOUNT_REGISTERED, .epoch = mount});
    expect(&test, APP_STATE_MOUNTING);
    worker_result(&test, APP_EVENT_MOUNT_EMPTY);
    expect(&test, APP_STATE_NEW_COLLECTION);
    expect_no_access(&test);
}

static void test_navigation_and_cancel(void)
{
    fixture_t test = {0};
    app_session_init(&test.session, 0);
    login(&test, true);
    assert(action(&test, APP_EVENT_START_ACCOUNT_SCAN) & APP_EFFECT_SCAN_ACCOUNT);
    expect(&test, APP_STATE_SCAN_ACCOUNT);
    app_epoch_t scan = app_session_epoch(&test.session);
    app_effects_t cancel = action(&test, APP_EVENT_CANCEL);
    assert(cancel & APP_EFFECT_CANCEL_WORK);
    assert(cancel & APP_EFFECT_CLEAR_INPUT);
    expect(&test, APP_STATE_UNLOCKED);
    dispatch(&test, (app_event_t){.kind = APP_EVENT_ACCOUNT_QR_ACCEPTED, .epoch = scan});
    expect(&test, APP_STATE_UNLOCKED);
    assert(app_session_can_show_codes(&test.session));

    action(&test, APP_EVENT_START_ACCOUNT_SCAN);
    scan = app_session_epoch(&test.session);
    action(&test, APP_EVENT_START_ACCOUNT_MANUAL);
    expect(&test, APP_STATE_MANUAL_ACCOUNT);
    dispatch(&test, (app_event_t){.kind = APP_EVENT_ACCOUNT_QR_ACCEPTED, .epoch = scan});
    expect(&test, APP_STATE_MANUAL_ACCOUNT);
}

static void test_session_cleanup_on_terminal_events(void)
{
    const app_event_kind_t endings[] = {
        APP_EVENT_LOCK, APP_EVENT_SLEEP, APP_EVENT_RESET, APP_EVENT_STORAGE_FAILED,
    };
    for (size_t i = 0; i < sizeof(endings) / sizeof(endings[0]); ++i) {
        fixture_t test = {0};
        app_session_init(&test.session, 0);
        login(&test, true);
        action(&test, APP_EVENT_START_ACCOUNT_SCAN);
        app_epoch_t original = app_session_epoch(&test.session);
        app_effects_t effects = endings[i] == APP_EVENT_STORAGE_FAILED
            ? worker_result(&test, endings[i])
            : action(&test, endings[i]);
        assert(effects & APP_EFFECT_CANCEL_WORK);
        assert(effects & APP_EFFECT_CLEAR_INPUT);
        assert(effects & APP_EFFECT_CLEAR_SESSION);
        expect_no_access(&test);
        assert(app_session_epoch(&test.session).session != original.session);
        app_state_t ended = test.session.state;
        dispatch(&test, (app_event_t){.kind = APP_EVENT_ACCOUNT_QR_ACCEPTED, .epoch = original});
        expect(&test, ended);
        expect_no_access(&test);
    }
}

static void test_interrupted_creation_requires_remount(void)
{
    fixture_t test = {0};
    app_session_init(&test.session, 0);
    boot_and_mount(&test, APP_EVENT_MOUNT_EMPTY);
    action(&test, APP_EVENT_START_SETUP);
    action(&test, APP_EVENT_PIN_ENTERED);
    action(&test, APP_EVENT_PIN_CONFIRMED);
    worker_result(&test, APP_EVENT_COLLECTION_PREPARED);
    action(&test, APP_EVENT_RECOVERY_ACKNOWLEDGED);
    expect(&test, APP_STATE_SAVING);
    app_epoch_t save = app_session_epoch(&test.session);

    action(&test, APP_EVENT_CANCEL);
    expect(&test, APP_STATE_SAVING);
    assert(app_session_can_write(&test.session, save));
    action(&test, APP_EVENT_SLEEP);
    expect(&test, APP_STATE_STORAGE_ERROR);
    expect_no_access(&test);
    assert(test.session.media == APP_MEDIA_UNCLASSIFIED);
    dispatch(&test, (app_event_t){.kind = APP_EVENT_SAVE_VERIFIED, .epoch = save});
    action(&test, APP_EVENT_START_SETUP);
    expect(&test, APP_STATE_STORAGE_ERROR);
    assert(action(&test, APP_EVENT_RETRY_MOUNT) & APP_EFFECT_MOUNT);
    expect(&test, APP_STATE_MOUNTING);
    worker_result(&test, APP_EVENT_MOUNT_REGISTERED);
    expect(&test, APP_STATE_LOCKED);
    expect_no_access(&test);

    // A delayed storage failure from the old session cannot lock this one.
    dispatch(&test, (app_event_t){.kind = APP_EVENT_STORAGE_FAILED, .epoch = save});
    expect(&test, APP_STATE_LOCKED);
}

static void test_existing_artifacts_block_initialization(void)
{
    fixture_t test = {0};
    app_session_init(&test.session, 0);
    boot_and_mount(&test, APP_EVENT_MOUNT_EXISTING);
    expect(&test, APP_STATE_COLLECTION_DETECTED);
    assert(action(&test, APP_EVENT_START_SETUP) == APP_EFFECT_NONE);
    assert(action(&test, APP_EVENT_SUBMIT_LOGIN_PIN) == APP_EFFECT_NONE);
    expect_no_access(&test);
    action(&test, APP_EVENT_CARD_REMOVED);
    expect(&test, APP_STATE_NO_CARD);
    expect_no_access(&test);
}

static void test_account_edits_without_clock(void)
{
    fixture_t test = {0};
    app_session_init(&test.session, 0);
    login(&test, false);
    expect(&test, APP_STATE_CLOCK_INVALID);
    assert(!app_session_can_show_codes(&test.session));
    action(&test, APP_EVENT_START_ACCOUNT_MANUAL);
    expect(&test, APP_STATE_MANUAL_ACCOUNT);
    action(&test, APP_EVENT_ACCOUNT_MANUAL_ACCEPTED);
    expect(&test, APP_STATE_CONFIRM_ACCOUNT);
    assert(action(&test, APP_EVENT_ACCOUNT_SAVE_CONFIRMED) & APP_EFFECT_SAVE);
    assert(app_session_can_write(&test.session, test.session.epoch));
    worker_result(&test, APP_EVENT_SAVE_VERIFIED);
    expect(&test, APP_STATE_CLOCK_INVALID);
    assert(!app_session_can_show_codes(&test.session));

    action(&test, APP_EVENT_OPEN_ACCOUNT_EDIT);
    expect(&test, APP_STATE_EDIT_ACCOUNT);
    action(&test, APP_EVENT_ACCOUNT_MANUAL_ACCEPTED);
    expect(&test, APP_STATE_CONFIRM_ACCOUNT);
    action(&test, APP_EVENT_CANCEL);
    expect(&test, APP_STATE_CLOCK_INVALID);
    action(&test, APP_EVENT_OPEN_ACCOUNT_EDIT);
    action(&test, APP_EVENT_CONFIRM_ACCOUNT_DELETE);
    expect(&test, APP_STATE_CONFIRM_DELETE);
    assert(action(&test, APP_EVENT_ACCOUNT_SAVE_CONFIRMED) & APP_EFFECT_SAVE);
    assert(test.session.pending_write == APP_WRITE_DELETE_ACCOUNT);
    app_epoch_t saving = test.session.epoch;
    action(&test, APP_EVENT_CARD_REMOVED);
    dispatch(&test, (app_event_t){.kind = APP_EVENT_SAVE_VERIFIED, .epoch = saving});
    expect(&test, APP_STATE_NO_CARD);
    expect_no_access(&test);
}

static void test_account_scan_without_clock(void)
{
    fixture_t test = {0};
    app_session_init(&test.session, 0);
    login(&test, false);
    expect(&test, APP_STATE_CLOCK_INVALID);
    assert(action(&test, APP_EVENT_START_ACCOUNT_SCAN) & APP_EFFECT_SCAN_ACCOUNT);
    expect(&test, APP_STATE_SCAN_ACCOUNT);
    assert(!app_session_can_show_codes(&test.session));
    app_epoch_t scan = test.session.epoch;
    action(&test, APP_EVENT_START_ACCOUNT_MANUAL);
    expect(&test, APP_STATE_MANUAL_ACCOUNT);
    dispatch(&test, (app_event_t){.kind = APP_EVENT_ACCOUNT_QR_ACCEPTED, .epoch = scan});
    expect(&test, APP_STATE_MANUAL_ACCOUNT);
    assert(action(&test, APP_EVENT_START_ACCOUNT_SCAN) & APP_EFFECT_SCAN_ACCOUNT);
    worker_result(&test, APP_EVENT_ACCOUNT_QR_ACCEPTED);
    expect(&test, APP_STATE_CONFIRM_ACCOUNT);
    assert(action(&test, APP_EVENT_ACCOUNT_SAVE_CONFIRMED) & APP_EFFECT_SAVE);
    worker_result(&test, APP_EVENT_SAVE_VERIFIED);
    expect(&test, APP_STATE_CLOCK_INVALID);
    assert(action(&test, APP_EVENT_START_ACCOUNT_SCAN) & APP_EFFECT_SCAN_ACCOUNT);
    scan = test.session.epoch;
    action(&test, APP_EVENT_CARD_REMOVED);
    dispatch(&test, (app_event_t){.kind = APP_EVENT_ACCOUNT_QR_ACCEPTED, .epoch = scan});
    expect(&test, APP_STATE_NO_CARD);
    expect_no_access(&test);
}

int main(void)
{
    test_existing_artifacts_block_initialization();
    test_account_edits_without_clock();
    test_account_scan_without_clock();
    test_collection_setup_and_write_permission();
    test_retry_clock_and_auto_lock();
    test_restored_retry_and_completion_at_idle_deadline();
    test_recovery_and_pin_change();
    test_card_replacement_and_stale_results();
    test_navigation_and_cancel();
    test_session_cleanup_on_terminal_events();
    test_interrupted_creation_requires_remount();
    puts("PASS: session setup, retry, recovery, PIN change, timeout, and stale results");
    return 0;
}
