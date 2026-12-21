#pragma once

#include <stddef.h>
#include <stdint.h>
#include "app_session.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    TOTP_SECRET_MAX = 128,
    TOTP_FIELD_MAX = 96,
    TOTP_URI_MAX = 2048,
    TOTP_CODE_MAX = 8,
    TOTP_PERIOD_MIN = 15,
    TOTP_PERIOD_MAX = 120,
};

typedef enum {
    TOTP_SHA1,
    TOTP_SHA256,
    TOTP_SHA512,
} totp_algorithm_t;

typedef enum {
    TOTP_OK,
    TOTP_INVALID_INPUT,
    TOTP_TOO_LONG,
    TOTP_UNSUPPORTED,
    TOTP_ISSUER_MISMATCH,
    TOTP_ACCESS_DENIED,
    TOTP_CRYPTO_ERROR,
} totp_result_t;

typedef struct {
    const char *data;
    size_t length;
} totp_text_t;

typedef struct {
    char issuer[TOTP_FIELD_MAX + 1];
    char account[TOTP_FIELD_MAX + 1];
    uint8_t secret[TOTP_SECRET_MAX];
    size_t secret_length;
    totp_algorithm_t algorithm;
    unsigned digits;
    unsigned period;
} totp_account_t;

// All input spans have explicit byte lengths. Outputs are cleared on failure.
// Manual input accepts spaces and hyphens in Base32; URI input does not.
totp_result_t totp_parse_uri(totp_text_t uri, totp_account_t *out);
totp_result_t totp_parse_manual(totp_text_t issuer, totp_text_t account,
                               totp_text_t secret, totp_algorithm_t algorithm,
                               unsigned digits, unsigned period, totp_account_t *out);
totp_result_t totp_validate_field(totp_text_t text, bool required);
bool totp_parameters_valid(totp_algorithm_t algorithm, unsigned digits, unsigned period);
void totp_account_clear(totp_account_t *account);
bool totp_same_identity(const totp_account_t *a, const totp_account_t *b);

typedef struct {
    bool valid;
    app_epoch_t epoch;
    uint64_t revision;
    uint64_t counter;
    char code[TOTP_CODE_MAX + 1];
} totp_cache_t;

typedef struct {
    char code[TOTP_CODE_MAX + 1];
    unsigned seconds_left;
} totp_display_t;

// Main task only. Each cache belongs to one account; change revision when its
// data changes (including secret or algorithm). Clear caches/displays on lock.
totp_result_t totp_refresh(const app_session_t *session, app_epoch_t epoch,
                           const totp_account_t *account, uint64_t revision,
                           int64_t utc_seconds, totp_cache_t *cache, totp_display_t *out);
void totp_cache_clear(totp_cache_t *cache);
void totp_display_clear(totp_display_t *display);

#ifdef __cplusplus
}
#endif
