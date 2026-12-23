#pragma once

#include "app_controller.h"
#include "vault_crypto_esp.h"
#include "totp.h"

enum {
    COLLECTION_RECOVERY_CHARS = 52,
    COLLECTION_GROUPED_CHARS = 64,
    COLLECTION_RECOVERY_URI_MAX = 112,
};

typedef struct {
    uint8_t key[VAULT_KEY_BYTES];
    uint8_t id[VAULT_ID_BYTES];
    bool has_id;
} collection_recovery_credential_t;

typedef enum {
    COLLECTION_RESULT_NONE,
    COLLECTION_RESULT_OK,
    COLLECTION_RESULT_WRONG_PIN,
    COLLECTION_RESULT_RETRY,
    COLLECTION_RESULT_NO_DEVICE,
    COLLECTION_RESULT_CORRUPT,
    COLLECTION_RESULT_STORAGE,
    COLLECTION_RESULT_ROOT,
    COLLECTION_RESULT_FULL,
    COLLECTION_RESULT_READ_ONLY,
    COLLECTION_RESULT_BUSY,
    COLLECTION_RESULT_DUPLICATE,
    COLLECTION_RESULT_INVALID_ACCOUNT,
    COLLECTION_RESULT_CAPACITY,
    COLLECTION_RESULT_CAMERA,
    COLLECTION_RESULT_RECOVERY_KEY,
    COLLECTION_RESULT_RECOVERY_VAULT,
} collection_result_t;

bool collection_init(void);
void collection_cleanup(app_effects_t effects, void *context);
void collection_update(void);
bool collection_root_available(void);
bool collection_retry_available(void);
bool collection_test_mode(void);
bool collection_read_pending(void);
bool collection_waiting(void);
collection_result_t collection_last_result(void);
unsigned collection_account_count(void);
bool collection_prepare(const uint8_t pin[VAULT_PIN_BYTES], const char *name);
bool collection_login(const uint8_t pin[VAULT_PIN_BYTES]);
bool collection_acknowledge(void);
bool collection_decode_recovery(const char *text, uint8_t key[VAULT_KEY_BYTES]);
bool collection_parse_recovery_qr(const char *text, size_t length, void *out);
bool collection_recover(const uint8_t key[VAULT_KEY_BYTES]);
bool collection_recovery_scan(void);
bool collection_recover_pin(const uint8_t pin[VAULT_PIN_BYTES]);

typedef struct {
    char issuer[TOTP_FIELD_MAX + 1];
    char account[TOTP_FIELD_MAX + 1];
    totp_algorithm_t algorithm;
    unsigned digits;
    unsigned period;
} collection_account_view_t;

// Main task only. No secret bytes are exposed to UI.
bool collection_name(char out[TOTP_FIELD_MAX + 1]);
bool collection_account_view(size_t index, collection_account_view_t *view);
bool collection_duplicate_scan_view(collection_account_view_t *view);
bool collection_draft_view(collection_account_view_t *view);
totp_result_t collection_account_code(size_t index, int64_t utc, totp_cache_t *cache, totp_display_t *display);
bool collection_account_prepare(size_t index, totp_text_t issuer, totp_text_t account,
    totp_text_t secret, bool replace_secret, totp_algorithm_t algorithm, unsigned digits, unsigned period);
bool collection_scan_start(bool qvga);
bool collection_account_save(void);
bool collection_account_delete(size_t index);


// Only available during the one-time recovery screen. Caller owns and clears
// its text buffers. The QR payload identifies the collection as well as key.
bool collection_recovery_text(char grouped[COLLECTION_GROUPED_CHARS + 1],
                              char uri[COLLECTION_RECOVERY_URI_MAX]);
void collection_encode_recovery(const uint8_t key[VAULT_KEY_BYTES], const uint8_t id[VAULT_ID_BYTES],
    char grouped[COLLECTION_GROUPED_CHARS + 1], char uri[COLLECTION_RECOVERY_URI_MAX]);
