#include "totp_internal.h"

#include <string.h>
#include "mbedtls/md.h"
#include "mbedtls/platform_util.h"

bool totp_parameters_valid(totp_algorithm_t algorithm, unsigned digits, unsigned period)
{
    return (algorithm == TOTP_SHA1 || algorithm == TOTP_SHA256 || algorithm == TOTP_SHA512) &&
           (digits == 6 || digits == 8) && period >= TOTP_PERIOD_MIN && period <= TOTP_PERIOD_MAX;
}

void totp_account_clear(totp_account_t *account)
{
    if (account) mbedtls_platform_zeroize(account, sizeof(*account));
}

void totp_cache_clear(totp_cache_t *cache)
{
    if (cache) mbedtls_platform_zeroize(cache, sizeof(*cache));
}

void totp_display_clear(totp_display_t *display)
{
    if (display) mbedtls_platform_zeroize(display, sizeof(*display));
}

bool totp_same_identity(const totp_account_t *a, const totp_account_t *b)
{
    return a && b && strcmp(a->issuer, b->issuer) == 0 && strcmp(a->account, b->account) == 0;
}

totp_result_t totp_counter_code(const totp_account_t *account, uint64_t counter,
                               char out[TOTP_CODE_MAX + 1])
{
    if (!out) return TOTP_INVALID_INPUT;
    mbedtls_platform_zeroize(out, TOTP_CODE_MAX + 1);
    if (!account || account->secret_length == 0 || account->secret_length > TOTP_SECRET_MAX ||
        !totp_parameters_valid(account->algorithm, account->digits, account->period)) {
        return TOTP_INVALID_INPUT;
    }

    mbedtls_md_type_t type = MBEDTLS_MD_SHA1;
    if (account->algorithm == TOTP_SHA256) type = MBEDTLS_MD_SHA256;
    if (account->algorithm == TOTP_SHA512) type = MBEDTLS_MD_SHA512;
    const mbedtls_md_info_t *info = mbedtls_md_info_from_type(type);
    if (!info) return TOTP_CRYPTO_ERROR;

    uint8_t message[8];
    for (size_t i = sizeof(message); i > 0; i--) {
        message[i - 1] = (uint8_t)counter;
        counter >>= 8;
    }

    uint8_t digest[64] = {0};
    int err = mbedtls_md_hmac(info, account->secret, account->secret_length,
                              message, sizeof(message), digest);
    if (err != 0) {
        mbedtls_platform_zeroize(digest, sizeof(digest));
        return TOTP_CRYPTO_ERROR;
    }

    const unsigned offset = digest[mbedtls_md_get_size(info) - 1] & 0x0f;
    uint32_t number = ((uint32_t)(digest[offset] & 0x7f) << 24) |
                      ((uint32_t)digest[offset + 1] << 16) |
                      ((uint32_t)digest[offset + 2] << 8) | digest[offset + 3];
    mbedtls_platform_zeroize(digest, sizeof(digest));
    for (unsigned i = account->digits; i > 0; i--) {
        out[i - 1] = '0' + number % 10;
        number /= 10;
    }
    return TOTP_OK;
}

totp_result_t totp_refresh(const app_session_t *session, app_epoch_t epoch,
                           const totp_account_t *account, uint64_t revision,
                           int64_t utc_seconds, totp_cache_t *cache, totp_display_t *out)
{
    totp_display_clear(out);
    if (!session || !app_session_can_show_codes(session) ||
        !app_epoch_equal(app_session_epoch(session), epoch) || utc_seconds < 0) {
        totp_cache_clear(cache);
        return TOTP_ACCESS_DENIED;
    }
    if (!account || !cache || !out || account->secret_length == 0 ||
        account->secret_length > TOTP_SECRET_MAX ||
        !totp_parameters_valid(account->algorithm, account->digits, account->period)) {
        totp_cache_clear(cache);
        return TOTP_INVALID_INPUT;
    }

    uint64_t counter = (uint64_t)utc_seconds / account->period;
    if (!cache->valid || !app_epoch_equal(cache->epoch, epoch) ||
        cache->revision != revision || cache->counter != counter) {
        totp_cache_clear(cache);
        totp_result_t result = totp_counter_code(account, counter, cache->code);
        if (result != TOTP_OK) return result;
        cache->epoch = epoch;
        cache->revision = revision;
        cache->counter = counter;
        cache->valid = true;
    }
    memcpy(out->code, cache->code, sizeof(out->code));
    out->seconds_left = account->period - (unsigned)((uint64_t)utc_seconds % account->period);
    return TOTP_OK;
}
