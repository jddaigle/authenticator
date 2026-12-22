#pragma once

#include <stdbool.h>
#include <stdint.h>

#define APP_SESSION_DEFAULT_IDLE_MS (UINT64_C(12) * 60 * 60 * 1000)

typedef enum {
    APP_STATE_BOOT,
    APP_STATE_NO_CARD,
    APP_STATE_MOUNTING,
    APP_STATE_NEW_COLLECTION,
    APP_STATE_COLLECTION_DETECTED,
    APP_STATE_CREATE_PIN,
    APP_STATE_CONFIRM_PIN,
    APP_STATE_PIN_MISMATCH,
    APP_STATE_PREPARING_COLLECTION,
    APP_STATE_SHOW_RECOVERY_ONCE,
    APP_STATE_LOCKED,
    APP_STATE_UNLOCKING,
    APP_STATE_WRONG_PIN,
    APP_STATE_RETRY_DELAY,
    APP_STATE_RECOVERY_REQUIRED,
    APP_STATE_RECOVERY_SCAN,
    APP_STATE_RECOVERY_MANUAL,
    APP_STATE_RECOVERING,
    APP_STATE_RECOVERY_FAILED,
    APP_STATE_UNLOCKED,
    APP_STATE_CLOCK_INVALID,
    APP_STATE_SCAN_ACCOUNT,
    APP_STATE_MANUAL_ACCOUNT,
    APP_STATE_CONFIRM_ACCOUNT,
    APP_STATE_EDIT_ACCOUNT,
    APP_STATE_CONFIRM_DELETE,
    APP_STATE_SETTINGS,
    APP_STATE_TIME_SETTINGS,
    APP_STATE_DEVICE_ACCESS,
    APP_STATE_VERIFY_CURRENT_PIN,
    APP_STATE_VERIFYING_CURRENT_PIN,
    APP_STATE_SAVING,
    APP_STATE_STORAGE_ERROR,
    APP_STATE_CORRUPT_VAULT,
    APP_STATE_VERIFY_BACKUP,
    APP_STATE_CONFIRM_BACKUP,
} app_state_t;

typedef enum {
    APP_PIN_NONE,
    APP_PIN_NEW_COLLECTION,
    APP_PIN_RECOVER_DEVICE,
    APP_PIN_CHANGE,
} app_pin_context_t;

typedef enum {
    APP_MEDIA_ABSENT,
    APP_MEDIA_UNCLASSIFIED,
    APP_MEDIA_EMPTY,
    APP_MEDIA_EXISTING,
    APP_MEDIA_REGISTERED,
    APP_MEDIA_UNREGISTERED,
    APP_MEDIA_CORRUPT,
} app_media_t;

typedef struct {
    uint64_t card;
    uint64_t session;
    uint64_t view;
} app_epoch_t;

typedef enum {
    APP_EVENT_BOOT_READY,
    APP_EVENT_RESET,
    APP_EVENT_CARD_INSERTED,
    APP_EVENT_CARD_REPLACED,
    APP_EVENT_CARD_REMOVED,
    APP_EVENT_RETRY_MOUNT,
    APP_EVENT_MOUNT_EMPTY,
    APP_EVENT_MOUNT_EXISTING,
    APP_EVENT_MOUNT_REGISTERED,
    APP_EVENT_MOUNT_UNREGISTERED,
    APP_EVENT_MOUNT_CORRUPT,
    APP_EVENT_MOUNT_FAILED,
    APP_EVENT_STORAGE_FAILED,
    APP_EVENT_LOCK,
    APP_EVENT_SLEEP,
    APP_EVENT_CANCEL,
    APP_EVENT_ACTIVITY,
    APP_EVENT_TICK,
    APP_EVENT_CLOCK_VALID,
    APP_EVENT_CLOCK_INVALID,
    APP_EVENT_START_SETUP,
    APP_EVENT_PIN_ENTERED,
    APP_EVENT_PIN_CONFIRMED,
    APP_EVENT_PIN_MISMATCH,
    APP_EVENT_RETRY_PIN,
    APP_EVENT_COLLECTION_PREPARED,
    APP_EVENT_COLLECTION_PREPARE_FAILED,
    APP_EVENT_RECOVERY_ACKNOWLEDGED,
    APP_EVENT_SUBMIT_LOGIN_PIN,
    APP_EVENT_UNLOCK_VERIFIED,
    APP_EVENT_UNLOCK_WRONG_PIN,
    APP_EVENT_UNLOCK_UNREGISTERED,
    APP_EVENT_UNLOCK_CORRUPT,
    APP_EVENT_START_RECOVERY_SCAN,
    APP_EVENT_START_RECOVERY_MANUAL,
    APP_EVENT_RECOVERY_QR_ACCEPTED,
    APP_EVENT_SUBMIT_RECOVERY_KEY,
    APP_EVENT_RECOVERY_VERIFIED,
    APP_EVENT_RECOVERY_REJECTED,
    APP_EVENT_OPEN_SETTINGS,
    APP_EVENT_OPEN_TIME_SETTINGS,
    APP_EVENT_OPEN_DEVICE_ACCESS,
    APP_EVENT_START_PIN_CHANGE,
    APP_EVENT_SUBMIT_CURRENT_PIN,
    APP_EVENT_CURRENT_PIN_VERIFIED,
    APP_EVENT_CURRENT_PIN_REJECTED,
    APP_EVENT_START_ACCOUNT_SCAN,
    APP_EVENT_START_ACCOUNT_MANUAL,
    APP_EVENT_ACCOUNT_QR_ACCEPTED,
    APP_EVENT_ACCOUNT_QR_FAILED,
    APP_EVENT_ACCOUNT_MANUAL_ACCEPTED,
    APP_EVENT_OPEN_ACCOUNT_EDIT,
    APP_EVENT_CONFIRM_ACCOUNT_DELETE,
    APP_EVENT_ACCOUNT_SAVE_CONFIRMED,
    APP_EVENT_DEVICE_REMOVAL_CONFIRMED,
    APP_EVENT_SAVE_VERIFIED,
    APP_EVENT_SAVE_FAILED,
    APP_EVENT_START_BACKUP_VERIFY,
    APP_EVENT_BACKUP_VERIFIED,
    APP_EVENT_BACKUP_REJECTED,
    APP_EVENT_BACKUP_RESTORE_CONFIRMED,
    APP_EVENT_WORK_REJECTED,
} app_event_kind_t;

typedef struct {
    app_event_kind_t kind;
    app_epoch_t epoch;       // Required for worker outcomes and storage failure notifications.
    uint64_t retry_delay_ms; // PIN failure delay or persisted delay supplied on registered mount.
} app_event_t;

typedef uint32_t app_effects_t;
enum {
    APP_EFFECT_NONE                  = 0,
    APP_EFFECT_CANCEL_WORK           = 1u << 0,
    APP_EFFECT_CLEAR_INPUT           = 1u << 1,
    APP_EFFECT_CLEAR_SESSION         = 1u << 2,
    APP_EFFECT_MOUNT                 = 1u << 3,
    APP_EFFECT_PREPARE_COLLECTION    = 1u << 4,
    APP_EFFECT_VERIFY_UNLOCK_PIN     = 1u << 5,
    APP_EFFECT_SCAN_RECOVERY         = 1u << 6,
    APP_EFFECT_VERIFY_RECOVERY       = 1u << 7,
    APP_EFFECT_VERIFY_CURRENT_PIN    = 1u << 8,
    APP_EFFECT_SCAN_ACCOUNT          = 1u << 9,
    APP_EFFECT_SAVE                  = 1u << 10,
    APP_EFFECT_VERIFY_BACKUP         = 1u << 11,
};
#define APP_EFFECT_START_WORK (APP_EFFECT_MOUNT | APP_EFFECT_PREPARE_COLLECTION | \
    APP_EFFECT_VERIFY_UNLOCK_PIN | APP_EFFECT_SCAN_RECOVERY | APP_EFFECT_VERIFY_RECOVERY | \
    APP_EFFECT_VERIFY_CURRENT_PIN | APP_EFFECT_SCAN_ACCOUNT | APP_EFFECT_SAVE | \
    APP_EFFECT_VERIFY_BACKUP)

typedef enum {
    APP_WRITE_NONE,
    APP_WRITE_CREATE_COLLECTION,
    APP_WRITE_REGISTER_RECOVERED_DEVICE,
    APP_WRITE_CHANGE_PIN,
    APP_WRITE_SAVE_ACCOUNT,
    APP_WRITE_DELETE_ACCOUNT,
    APP_WRITE_REMOVE_DEVICE,
    APP_WRITE_RESTORE_BACKUP,
} app_write_t;

// Owned by the UI/main task. This contains metadata only. Credential and payload
// owners act on the returned effects, keeping sensitive bytes outside the model.
typedef struct {
    app_state_t state;
    app_pin_context_t pin_context;
    app_media_t media;
    app_write_t pending_write;
    app_epoch_t epoch;
    bool authenticated;
    bool clock_trusted;
    uint64_t idle_timeout_ms;
    uint64_t last_activity_ms;
    uint64_t retry_since_ms;
    uint64_t retry_delay_ms;
} app_session_t;

// Pass zero to select the default idle timeout.
void app_session_init(app_session_t *session, uint64_t idle_timeout_ms);
// now_ms must come from a monotonic clock. On any epoch change update worker
// permissions first, then perform cancellation/cleanup, then submit new work.
// Each effect uses the epoch returned after dispatch, never the input epoch.
app_effects_t app_session_dispatch(app_session_t *session, app_event_t event, uint64_t now_ms);
app_epoch_t app_session_epoch(const app_session_t *session);
bool app_epoch_equal(app_epoch_t a, app_epoch_t b);
bool app_session_can_show_codes(const app_session_t *session);
bool app_session_can_write(const app_session_t *session, app_epoch_t epoch);
