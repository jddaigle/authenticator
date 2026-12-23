#include "app_session.h"

static app_effects_t enter(app_session_t *session, app_state_t state)
{
    if (session->state == state) {
        return APP_EFFECT_NONE;
    }
    session->state = state;
    ++session->epoch.view;
    return APP_EFFECT_CANCEL_WORK;
}

static app_effects_t clear_session(app_session_t *session)
{
    session->authenticated = false;
    session->pin_context = APP_PIN_NONE;
    session->pending_write = APP_WRITE_NONE;
    ++session->epoch.session;
    return APP_EFFECT_CANCEL_WORK | APP_EFFECT_CLEAR_INPUT | APP_EFFECT_CLEAR_SESSION;
}

static bool has_card(const app_session_t *session)
{
    return session->media != APP_MEDIA_ABSENT;
}

static bool retry_active(const app_session_t *session, uint64_t now_ms)
{
    return session->retry_delay_ms != 0 &&
           (now_ms < session->retry_since_ms ||
            now_ms - session->retry_since_ms < session->retry_delay_ms);
}

static void extend_retry(app_session_t *session, uint64_t delay_ms, uint64_t now_ms)
{
    uint64_t remaining_ms = 0;
    if (retry_active(session, now_ms)) {
        remaining_ms = now_ms < session->retry_since_ms ? session->retry_delay_ms :
                       session->retry_delay_ms - (now_ms - session->retry_since_ms);
    }
    if (delay_ms > remaining_ms) {
        session->retry_since_ms = now_ms;
        session->retry_delay_ms = delay_ms;
    }
}

static app_state_t locked_state(const app_session_t *session, uint64_t now_ms)
{
    switch (session->media) {
    case APP_MEDIA_ABSENT:
        return APP_STATE_NO_CARD;
    case APP_MEDIA_EMPTY:
        return APP_STATE_NEW_COLLECTION;
    case APP_MEDIA_EXISTING:
        return APP_STATE_COLLECTION_DETECTED;
    case APP_MEDIA_REGISTERED:
        return retry_active(session, now_ms) ? APP_STATE_RETRY_DELAY : APP_STATE_LOCKED;
    case APP_MEDIA_UNREGISTERED:
        return APP_STATE_RECOVERY_REQUIRED;
    case APP_MEDIA_CORRUPT:
        return APP_STATE_CORRUPT_VAULT;
    case APP_MEDIA_UNCLASSIFIED:
    default:
        return APP_STATE_STORAGE_ERROR;
    }
}

static app_state_t authenticated_home(const app_session_t *session)
{
    return session->clock_trusted ? APP_STATE_UNLOCKED : APP_STATE_CLOCK_INVALID;
}

static app_effects_t lock_session(app_session_t *session, uint64_t now_ms)
{
    // The canceled write may have reached the card before invalidation.
    if (session->state == APP_STATE_SAVING && has_card(session)) {
        session->media = APP_MEDIA_UNCLASSIFIED;
    }
    app_effects_t effects = clear_session(session);
    return effects | enter(session, locked_state(session, now_ms));
}

static app_effects_t storage_error(app_session_t *session)
{
    app_effects_t effects = clear_session(session);
    if (has_card(session)) {
        session->media = APP_MEDIA_UNCLASSIFIED;
        return effects | enter(session, APP_STATE_STORAGE_ERROR);
    }
    return effects | enter(session, APP_STATE_NO_CARD);
}

static app_effects_t replace_media(app_session_t *session, app_media_t media)
{
    session->media = media;
    session->retry_since_ms = 0;
    session->retry_delay_ms = 0;
    ++session->epoch.card;
    return clear_session(session);
}

static app_effects_t start_mount(app_session_t *session)
{
    session->media = APP_MEDIA_UNCLASSIFIED;
    return enter(session, APP_STATE_MOUNTING) | APP_EFFECT_MOUNT;
}

static app_effects_t start_write(app_session_t *session, app_write_t write)
{
    session->pending_write = write;
    return enter(session, APP_STATE_SAVING) | APP_EFFECT_SAVE;
}

static app_effects_t begin_pin_entry(app_session_t *session, app_pin_context_t context)
{
    session->pin_context = context;
    return enter(session, APP_STATE_CREATE_PIN);
}

static bool has_active_material(const app_session_t *session)
{
    if (session->authenticated || session->pin_context != APP_PIN_NONE) {
        return true;
    }
    switch (session->state) {
    case APP_STATE_UNLOCKING:
    case APP_STATE_RECOVERY_SCAN:
    case APP_STATE_RECOVERY_MANUAL:
    case APP_STATE_RECOVERING:
    case APP_STATE_VERIFY_BACKUP:
    case APP_STATE_CONFIRM_BACKUP:
    case APP_STATE_SAVING:
        return true;
    default:
        return false;
    }
}

static bool expects_work(app_state_t state)
{
    switch (state) {
    case APP_STATE_MOUNTING:
    case APP_STATE_PREPARING_COLLECTION:
    case APP_STATE_UNLOCKING:
    case APP_STATE_RECOVERY_SCAN:
    case APP_STATE_RECOVERING:
    case APP_STATE_VERIFYING_CURRENT_PIN:
    case APP_STATE_SCAN_ACCOUNT:
    case APP_STATE_SAVING:
    case APP_STATE_VERIFY_BACKUP:
        return true;
    default:
        return false;
    }
}

static bool is_worker_event(app_event_kind_t kind)
{
    switch (kind) {
    case APP_EVENT_MOUNT_EMPTY:
    case APP_EVENT_MOUNT_EXISTING:
    case APP_EVENT_MOUNT_REGISTERED:
    case APP_EVENT_MOUNT_UNREGISTERED:
    case APP_EVENT_MOUNT_CORRUPT:
    case APP_EVENT_MOUNT_FAILED:
    case APP_EVENT_COLLECTION_PREPARED:
    case APP_EVENT_COLLECTION_PREPARE_FAILED:
    case APP_EVENT_UNLOCK_VERIFIED:
    case APP_EVENT_UNLOCK_WRONG_PIN:
    case APP_EVENT_UNLOCK_UNREGISTERED:
    case APP_EVENT_UNLOCK_CORRUPT:
    case APP_EVENT_RECOVERY_QR_ACCEPTED:
    case APP_EVENT_RECOVERY_VERIFIED:
    case APP_EVENT_RECOVERY_REJECTED:
    case APP_EVENT_CURRENT_PIN_VERIFIED:
    case APP_EVENT_CURRENT_PIN_REJECTED:
    case APP_EVENT_ACCOUNT_QR_ACCEPTED:
    case APP_EVENT_ACCOUNT_QR_FAILED:
    case APP_EVENT_SAVE_VERIFIED:
    case APP_EVENT_SAVE_FAILED:
    case APP_EVENT_BACKUP_VERIFIED:
    case APP_EVENT_BACKUP_REJECTED:
    case APP_EVENT_WORK_REJECTED:
        return true;
    default:
        return false;
    }
}

static app_effects_t mount_result(app_session_t *session, app_event_t event, uint64_t now_ms)
{
    if (session->state != APP_STATE_MOUNTING) {
        return APP_EFFECT_NONE;
    }
    switch (event.kind) {
    case APP_EVENT_MOUNT_EMPTY:
        session->media = APP_MEDIA_EMPTY;
        break;
    case APP_EVENT_MOUNT_EXISTING:
        session->media = APP_MEDIA_EXISTING;
        break;
    case APP_EVENT_MOUNT_REGISTERED:
        session->media = APP_MEDIA_REGISTERED;
        extend_retry(session, event.retry_delay_ms, now_ms);
        break;
    case APP_EVENT_MOUNT_UNREGISTERED:
        session->media = APP_MEDIA_UNREGISTERED;
        break;
    case APP_EVENT_MOUNT_CORRUPT:
        session->media = APP_MEDIA_CORRUPT;
        break;
    case APP_EVENT_MOUNT_FAILED:
        return storage_error(session);
    default:
        return APP_EFFECT_NONE;
    }
    return enter(session, locked_state(session, now_ms));
}

static app_effects_t pin_rejected(app_session_t *session, app_event_t event, uint64_t now_ms)
{
    if (event.retry_delay_ms == 0 && session->state == APP_STATE_VERIFYING_CURRENT_PIN) {
        return enter(session, APP_STATE_VERIFY_CURRENT_PIN) | APP_EFFECT_CLEAR_INPUT;
    }

    // Locking preserves the current card's retry delay. A durable retry policy
    // must supply this delay again after mount or restart.
    extend_retry(session, event.retry_delay_ms, now_ms);
    app_effects_t effects = clear_session(session);
    return effects | enter(session, retry_active(session, now_ms) ?
                           APP_STATE_RETRY_DELAY : APP_STATE_WRONG_PIN);
}

static app_effects_t save_verified(app_session_t *session)
{
    if (session->state != APP_STATE_SAVING || session->pending_write == APP_WRITE_NONE) {
        return APP_EFFECT_NONE;
    }
    app_write_t completed = session->pending_write;
    session->pending_write = APP_WRITE_NONE;
    session->pin_context = APP_PIN_NONE;

    if (completed == APP_WRITE_RESTORE_BACKUP) {
        app_effects_t effects = clear_session(session);
        return effects | start_mount(session);
    }
    if (completed == APP_WRITE_CREATE_COLLECTION ||
        completed == APP_WRITE_REGISTER_RECOVERED_DEVICE) {
        session->media = APP_MEDIA_REGISTERED;
        session->authenticated = true;
        session->retry_delay_ms = 0;
    }
    if (completed == APP_WRITE_REMOVE_DEVICE) {
        return enter(session, APP_STATE_DEVICE_ACCESS) | APP_EFFECT_CLEAR_INPUT;
    }
    if (completed == APP_WRITE_CHANGE_PIN) {
        return enter(session, APP_STATE_SETTINGS) | APP_EFFECT_CLEAR_INPUT;
    }
    return enter(session, authenticated_home(session)) | APP_EFFECT_CLEAR_INPUT;
}

static app_effects_t worker_result(app_session_t *session, app_event_t event, uint64_t now_ms)
{
    if (!app_epoch_equal(session->epoch, event.epoch)) {
        return APP_EFFECT_NONE;
    }
    switch (event.kind) {
    case APP_EVENT_MOUNT_EMPTY:
    case APP_EVENT_MOUNT_EXISTING:
    case APP_EVENT_MOUNT_REGISTERED:
    case APP_EVENT_MOUNT_UNREGISTERED:
    case APP_EVENT_MOUNT_CORRUPT:
    case APP_EVENT_MOUNT_FAILED:
        return mount_result(session, event, now_ms);
    case APP_EVENT_COLLECTION_PREPARED:
        if (session->state == APP_STATE_PREPARING_COLLECTION) {
            return enter(session, APP_STATE_SHOW_RECOVERY_ONCE);
        }
        break;
    case APP_EVENT_COLLECTION_PREPARE_FAILED:
        if (session->state == APP_STATE_PREPARING_COLLECTION) {
            return lock_session(session, now_ms);
        }
        break;
    case APP_EVENT_UNLOCK_VERIFIED:
        if (session->state == APP_STATE_UNLOCKING) {
            session->authenticated = true;
            session->retry_delay_ms = 0;
            return enter(session, authenticated_home(session)) | APP_EFFECT_CLEAR_INPUT;
        }
        break;
    case APP_EVENT_UNLOCK_WRONG_PIN:
        if (session->state == APP_STATE_UNLOCKING) {
            return pin_rejected(session, event, now_ms);
        }
        break;
    case APP_EVENT_UNLOCK_UNREGISTERED:
    case APP_EVENT_UNLOCK_CORRUPT:
        if (session->state == APP_STATE_UNLOCKING) {
            session->media = event.kind == APP_EVENT_UNLOCK_UNREGISTERED ? APP_MEDIA_UNREGISTERED : APP_MEDIA_CORRUPT;
            return clear_session(session) | enter(session, locked_state(session, now_ms));
        }
        break;
    case APP_EVENT_RECOVERY_QR_ACCEPTED:
        if (session->state == APP_STATE_RECOVERY_SCAN) {
            return enter(session, APP_STATE_RECOVERY_MANUAL) | APP_EFFECT_CLEAR_INPUT;
        }
        break;
    case APP_EVENT_RECOVERY_VERIFIED:
        if (session->state == APP_STATE_RECOVERING) {
            return begin_pin_entry(session, APP_PIN_RECOVER_DEVICE);
        }
        break;
    case APP_EVENT_RECOVERY_REJECTED:
        if (session->state == APP_STATE_RECOVERING || session->state == APP_STATE_RECOVERY_SCAN) {
            app_effects_t effects = clear_session(session);
            return effects | enter(session, APP_STATE_RECOVERY_FAILED);
        }
        break;
    case APP_EVENT_CURRENT_PIN_VERIFIED:
        if (session->state == APP_STATE_VERIFYING_CURRENT_PIN && session->authenticated) {
            return begin_pin_entry(session, APP_PIN_CHANGE) | APP_EFFECT_CLEAR_INPUT;
        }
        break;
    case APP_EVENT_CURRENT_PIN_REJECTED:
        if (session->state == APP_STATE_VERIFYING_CURRENT_PIN) {
            return pin_rejected(session, event, now_ms);
        }
        break;
    case APP_EVENT_ACCOUNT_QR_ACCEPTED:
        if (session->state == APP_STATE_SCAN_ACCOUNT && session->authenticated) {
            return enter(session, APP_STATE_CONFIRM_ACCOUNT);
        }
        break;
    case APP_EVENT_ACCOUNT_QR_FAILED:
        if (session->state == APP_STATE_SCAN_ACCOUNT && session->authenticated) {
            return enter(session, APP_STATE_MANUAL_ACCOUNT) | APP_EFFECT_CLEAR_INPUT;
        }
        break;
    case APP_EVENT_SAVE_VERIFIED:
        return save_verified(session);
    case APP_EVENT_SAVE_FAILED:
        if (session->state == APP_STATE_SAVING) {
            return storage_error(session);
        }
        break;
    case APP_EVENT_BACKUP_VERIFIED:
        if (session->state == APP_STATE_VERIFY_BACKUP) {
            return enter(session, APP_STATE_CONFIRM_BACKUP);
        }
        break;
    case APP_EVENT_BACKUP_REJECTED:
        if (session->state == APP_STATE_VERIFY_BACKUP) {
            extend_retry(session, event.retry_delay_ms, now_ms);
            return lock_session(session, now_ms);
        }
        break;
    case APP_EVENT_WORK_REJECTED:
        if (session->state == APP_STATE_SCAN_ACCOUNT) {
            return enter(session, APP_STATE_MANUAL_ACCOUNT) | APP_EFFECT_CLEAR_INPUT;
        }
        if (session->state == APP_STATE_RECOVERY_SCAN) {
            return enter(session, APP_STATE_RECOVERY_MANUAL) | APP_EFFECT_CLEAR_INPUT;
        }
        if (expects_work(session->state)) {
            return storage_error(session);
        }
        break;
    default:
        break;
    }
    return APP_EFFECT_NONE;
}

static app_effects_t cancel(app_session_t *session, uint64_t now_ms)
{
    switch (session->state) {
    case APP_STATE_BOOT:
    case APP_STATE_NO_CARD:
    case APP_STATE_NEW_COLLECTION:
    case APP_STATE_COLLECTION_DETECTED:
    case APP_STATE_LOCKED:
    case APP_STATE_RETRY_DELAY:
    case APP_STATE_STORAGE_ERROR:
    case APP_STATE_CORRUPT_VAULT:
    case APP_STATE_RECOVERY_REQUIRED:
    case APP_STATE_SAVING:
        // Saving blocks navigation. Hard lock, media loss, and idle expiry
        // still invalidate pending work.
        return APP_EFFECT_NONE;
    default:
        break;
    }
    if (!session->authenticated) {
        return lock_session(session, now_ms);
    }
    app_state_t target = authenticated_home(session);
    if (session->state == APP_STATE_TIME_SETTINGS ||
        session->state == APP_STATE_DEVICE_ACCESS ||
        session->state == APP_STATE_VERIFY_CURRENT_PIN ||
        session->state == APP_STATE_VERIFYING_CURRENT_PIN ||
        session->pin_context == APP_PIN_CHANGE) {
        target = APP_STATE_SETTINGS;
    }
    session->pin_context = APP_PIN_NONE;
    return enter(session, target) | APP_EFFECT_CLEAR_INPUT;
}

static bool can_start_recovery_from(app_state_t state)
{
    switch (state) {
    case APP_STATE_LOCKED:
    case APP_STATE_WRONG_PIN:
    case APP_STATE_RETRY_DELAY:
    case APP_STATE_RECOVERY_REQUIRED:
    case APP_STATE_RECOVERY_FAILED:
    case APP_STATE_RECOVERY_SCAN:
    case APP_STATE_RECOVERY_MANUAL:
        return true;
    default:
        return false;
    }
}

static app_effects_t user_event(app_session_t *session, app_event_kind_t kind, uint64_t now_ms)
{
    switch (kind) {
    case APP_EVENT_CANCEL:
        return cancel(session, now_ms);
    case APP_EVENT_RETRY_MOUNT:
        if (session->state == APP_STATE_STORAGE_ERROR && has_card(session)) {
            return start_mount(session);
        }
        break;
    case APP_EVENT_START_SETUP:
        if (session->state == APP_STATE_NEW_COLLECTION) {
            return begin_pin_entry(session, APP_PIN_NEW_COLLECTION);
        }
        break;
    case APP_EVENT_PIN_ENTERED:
        if (session->state == APP_STATE_CREATE_PIN) {
            return enter(session, APP_STATE_CONFIRM_PIN);
        }
        break;
    case APP_EVENT_PIN_MISMATCH:
        if (session->state == APP_STATE_CONFIRM_PIN) {
            return enter(session, APP_STATE_PIN_MISMATCH) | APP_EFFECT_CLEAR_INPUT;
        }
        break;
    case APP_EVENT_RETRY_PIN:
        if (session->state == APP_STATE_PIN_MISMATCH) {
            return enter(session, APP_STATE_CREATE_PIN);
        }
        if (session->state == APP_STATE_WRONG_PIN) {
            return enter(session, locked_state(session, now_ms));
        }
        break;
    case APP_EVENT_PIN_CONFIRMED:
        if (session->state != APP_STATE_CONFIRM_PIN) {
            break;
        }
        switch (session->pin_context) {
        case APP_PIN_NEW_COLLECTION:
            return enter(session, APP_STATE_PREPARING_COLLECTION) | APP_EFFECT_PREPARE_COLLECTION;
        case APP_PIN_RECOVER_DEVICE:
            return start_write(session, APP_WRITE_REGISTER_RECOVERED_DEVICE);
        case APP_PIN_CHANGE:
            return start_write(session, APP_WRITE_CHANGE_PIN);
        case APP_PIN_NONE:
            break;
        }
        break;
    case APP_EVENT_RECOVERY_ACKNOWLEDGED:
        if (session->state == APP_STATE_SHOW_RECOVERY_ONCE &&
            session->pin_context == APP_PIN_NEW_COLLECTION) {
            return start_write(session, APP_WRITE_CREATE_COLLECTION);
        }
        break;
    case APP_EVENT_SUBMIT_LOGIN_PIN:
        if ((session->state == APP_STATE_LOCKED || session->state == APP_STATE_WRONG_PIN) &&
            session->media == APP_MEDIA_REGISTERED && !retry_active(session, now_ms)) {
            return enter(session, APP_STATE_UNLOCKING) | APP_EFFECT_VERIFY_UNLOCK_PIN;
        }
        break;
    case APP_EVENT_START_RECOVERY_SCAN:
        if (session->state != APP_STATE_RECOVERY_SCAN && can_start_recovery_from(session->state)) {
            return enter(session, APP_STATE_RECOVERY_SCAN) |
                   APP_EFFECT_CLEAR_INPUT | APP_EFFECT_SCAN_RECOVERY;
        }
        break;
    case APP_EVENT_START_RECOVERY_MANUAL:
        if (session->state != APP_STATE_RECOVERY_MANUAL && can_start_recovery_from(session->state)) {
            return enter(session, APP_STATE_RECOVERY_MANUAL) | APP_EFFECT_CLEAR_INPUT;
        }
        break;
    case APP_EVENT_SUBMIT_RECOVERY_KEY:
        if (session->state == APP_STATE_RECOVERY_MANUAL) {
            return enter(session, APP_STATE_RECOVERING) | APP_EFFECT_VERIFY_RECOVERY;
        }
        break;
    case APP_EVENT_OPEN_SETTINGS:
        if (session->state == APP_STATE_UNLOCKED || session->state == APP_STATE_CLOCK_INVALID) {
            return enter(session, APP_STATE_SETTINGS);
        }
        break;
    case APP_EVENT_OPEN_TIME_SETTINGS:
        if (session->state == APP_STATE_SETTINGS || session->state == APP_STATE_CLOCK_INVALID) {
            return enter(session, APP_STATE_TIME_SETTINGS);
        }
        break;
    case APP_EVENT_OPEN_DEVICE_ACCESS:
        if (session->state == APP_STATE_SETTINGS && session->authenticated) {
            return enter(session, APP_STATE_DEVICE_ACCESS);
        }
        break;
    case APP_EVENT_START_PIN_CHANGE:
        if (session->state == APP_STATE_DEVICE_ACCESS || session->state == APP_STATE_SETTINGS) {
            return enter(session, APP_STATE_VERIFY_CURRENT_PIN);
        }
        break;
    case APP_EVENT_SUBMIT_CURRENT_PIN:
        if (session->state == APP_STATE_VERIFY_CURRENT_PIN && session->authenticated) {
            return enter(session, APP_STATE_VERIFYING_CURRENT_PIN) | APP_EFFECT_VERIFY_CURRENT_PIN;
        }
        break;
    case APP_EVENT_START_ACCOUNT_SCAN:
        if (session->authenticated && (session->state == APP_STATE_MANUAL_ACCOUNT ||
            session->state == APP_STATE_UNLOCKED || session->state == APP_STATE_CLOCK_INVALID)) {
            return enter(session, APP_STATE_SCAN_ACCOUNT) | APP_EFFECT_SCAN_ACCOUNT | APP_EFFECT_CLEAR_INPUT;
        }
        break;
    case APP_EVENT_START_ACCOUNT_MANUAL:
        if (session->authenticated && (session->state == APP_STATE_SCAN_ACCOUNT ||
            session->state == APP_STATE_UNLOCKED || session->state == APP_STATE_CLOCK_INVALID)) {
            return enter(session, APP_STATE_MANUAL_ACCOUNT) | APP_EFFECT_CLEAR_INPUT;
        }
        break;
    case APP_EVENT_ACCOUNT_MANUAL_ACCEPTED:
        if (session->authenticated && (session->state == APP_STATE_MANUAL_ACCOUNT || session->state == APP_STATE_EDIT_ACCOUNT)) {
            return enter(session, APP_STATE_CONFIRM_ACCOUNT);
        }
        break;
    case APP_EVENT_OPEN_ACCOUNT_EDIT:
        if (session->authenticated && (session->state == APP_STATE_UNLOCKED || session->state == APP_STATE_CLOCK_INVALID)) {
            return enter(session, APP_STATE_EDIT_ACCOUNT);
        }
        break;
    case APP_EVENT_CONFIRM_ACCOUNT_DELETE:
        if (session->state == APP_STATE_EDIT_ACCOUNT && session->authenticated) {
            return enter(session, APP_STATE_CONFIRM_DELETE);
        }
        break;
    case APP_EVENT_ACCOUNT_SAVE_CONFIRMED:
        if (session->authenticated && session->state == APP_STATE_CONFIRM_DELETE) {
            return start_write(session, APP_WRITE_DELETE_ACCOUNT);
        }
        if (session->authenticated && (session->state == APP_STATE_CONFIRM_ACCOUNT ||
                                       session->state == APP_STATE_EDIT_ACCOUNT)) {
            return start_write(session, APP_WRITE_SAVE_ACCOUNT);
        }
        break;
    case APP_EVENT_DEVICE_REMOVAL_CONFIRMED:
        if (session->state == APP_STATE_DEVICE_ACCESS && session->authenticated) {
            return start_write(session, APP_WRITE_REMOVE_DEVICE);
        }
        break;
    case APP_EVENT_START_BACKUP_VERIFY:
        if (!retry_active(session, now_ms) &&
            (session->state == APP_STATE_CORRUPT_VAULT || session->state == APP_STATE_STORAGE_ERROR ||
             session->state == APP_STATE_LOCKED || session->state == APP_STATE_RECOVERY_REQUIRED)) {
            return enter(session, APP_STATE_VERIFY_BACKUP) | APP_EFFECT_VERIFY_BACKUP;
        }
        break;
    case APP_EVENT_BACKUP_RESTORE_CONFIRMED:
        if (session->state == APP_STATE_CONFIRM_BACKUP) {
            return start_write(session, APP_WRITE_RESTORE_BACKUP);
        }
        break;
    default:
        break;
    }
    return APP_EFFECT_NONE;
}

static app_effects_t set_clock_trust(app_session_t *session, bool trusted)
{
    session->clock_trusted = trusted;
    if (trusted && session->state == APP_STATE_CLOCK_INVALID) {
        return enter(session, authenticated_home(session));
    }
    if (!trusted && session->state == APP_STATE_UNLOCKED) {
        return enter(session, APP_STATE_CLOCK_INVALID);
    }
    return APP_EFFECT_NONE;
}

void app_session_init(app_session_t *session, uint64_t idle_timeout_ms)
{
    *session = (app_session_t) {
        .state = APP_STATE_BOOT,
        .media = APP_MEDIA_ABSENT,
        .epoch = {.card = 1, .session = 1, .view = 1},
        .idle_timeout_ms = idle_timeout_ms != 0 ? idle_timeout_ms : APP_SESSION_DEFAULT_IDLE_MS,
    };
}

app_epoch_t app_session_epoch(const app_session_t *session)
{
    return session->epoch;
}

bool app_epoch_equal(app_epoch_t a, app_epoch_t b)
{
    return a.card == b.card && a.session == b.session && a.view == b.view;
}

bool app_session_can_show_codes(const app_session_t *session)
{
    return session->state == APP_STATE_UNLOCKED && session->authenticated &&
           session->media == APP_MEDIA_REGISTERED && session->clock_trusted;
}

bool app_session_can_write(const app_session_t *session, app_epoch_t epoch)
{
    if (session->state != APP_STATE_SAVING || !has_card(session) ||
        !app_epoch_equal(session->epoch, epoch)) {
        return false;
    }
    switch (session->pending_write) {
    case APP_WRITE_CREATE_COLLECTION:
        return session->pin_context == APP_PIN_NEW_COLLECTION && session->media == APP_MEDIA_EMPTY;
    case APP_WRITE_REGISTER_RECOVERED_DEVICE:
        return session->pin_context == APP_PIN_RECOVER_DEVICE &&
               (session->media == APP_MEDIA_REGISTERED || session->media == APP_MEDIA_UNREGISTERED);
    case APP_WRITE_CHANGE_PIN:
        return session->pin_context == APP_PIN_CHANGE && session->authenticated &&
               session->media == APP_MEDIA_REGISTERED;
    case APP_WRITE_SAVE_ACCOUNT:
    case APP_WRITE_DELETE_ACCOUNT:
    case APP_WRITE_REMOVE_DEVICE:
        return session->authenticated && session->media == APP_MEDIA_REGISTERED;
    case APP_WRITE_RESTORE_BACKUP:
        return true; // SAVING reached only after verified backup and explicit confirmation.
    default:
        return false;
    }
}

app_effects_t app_session_dispatch(app_session_t *session, app_event_t event, uint64_t now_ms)
{
    // Media signals take precedence over inactivity and worker completions.
    switch (event.kind) {
    case APP_EVENT_RESET: {
        app_effects_t effects = replace_media(session, APP_MEDIA_ABSENT);
        session->clock_trusted = false;
        return effects | enter(session, APP_STATE_BOOT);
    }
    case APP_EVENT_CARD_REMOVED: {
        if (!has_card(session) && session->state == APP_STATE_NO_CARD) {
            return APP_EFFECT_NONE;
        }
        app_effects_t effects = replace_media(session, APP_MEDIA_ABSENT);
        return effects | enter(session, APP_STATE_NO_CARD);
    }
    case APP_EVENT_CARD_INSERTED:
        if (has_card(session)) {
            return APP_EFFECT_NONE;
        }
        /* fall through */
    case APP_EVENT_CARD_REPLACED: {
        app_effects_t effects = replace_media(session, APP_MEDIA_UNCLASSIFIED);
        return effects | start_mount(session);
    }
    case APP_EVENT_STORAGE_FAILED:
        return app_epoch_equal(session->epoch, event.epoch) ?
               storage_error(session) : APP_EFFECT_NONE;
    case APP_EVENT_LOCK:
    case APP_EVENT_SLEEP:
        return lock_session(session, now_ms);
    default:
        break;
    }

    // A worker arriving exactly at the idle deadline cannot reopen the session.
    if (has_active_material(session) &&
        (now_ms < session->last_activity_ms ||
         now_ms - session->last_activity_ms >= session->idle_timeout_ms)) {
        // Remember clock observations even when this event also expires the session.
        if (event.kind == APP_EVENT_CLOCK_VALID || event.kind == APP_EVENT_CLOCK_INVALID) {
            session->clock_trusted = event.kind == APP_EVENT_CLOCK_VALID;
        }
        return lock_session(session, now_ms);
    }

    if (event.kind == APP_EVENT_CLOCK_VALID || event.kind == APP_EVENT_CLOCK_INVALID) {
        return set_clock_trust(session, event.kind == APP_EVENT_CLOCK_VALID);
    }
    if (event.kind == APP_EVENT_BOOT_READY && session->state == APP_STATE_BOOT) {
        return enter(session, APP_STATE_NO_CARD);
    }
    if (session->state == APP_STATE_RETRY_DELAY && !retry_active(session, now_ms)) {
        session->retry_delay_ms = 0;
        return enter(session, locked_state(session, now_ms));
    }
    if (is_worker_event(event.kind)) {
        return worker_result(session, event, now_ms);
    }
    if (event.kind == APP_EVENT_ACTIVITY) {
        session->last_activity_ms = now_ms;
        return APP_EFFECT_NONE;
    }

    app_effects_t effects = user_event(session, event.kind, now_ms);
    if (effects != APP_EFFECT_NONE) {
        session->last_activity_ms = now_ms;
    }
    return effects;
}
