#include "totp_diagnostic.h"
#include "totp_internal.h"

#include <string.h>

#define TEXT(s) ((totp_text_t){s, sizeof(s) - 1})

static const char *const public_keys[] = {
    "12345678901234567890",
    "12345678901234567890123456789012",
    "1234567890123456789012345678901234567890123456789012345678901234",
};

static totp_account_t fixture(totp_algorithm_t algorithm, unsigned digits)
{
    totp_account_t account = {
        .algorithm = algorithm,
        .digits = digits,
        .period = 30,
    };
    account.secret_length = strlen(public_keys[algorithm]);
    memcpy(account.secret, public_keys[algorithm], account.secret_length);
    return account;
}

totp_diagnostic_result_t totp_diagnostic_run(void)
{
    static const int64_t times[] = {59, 1111111109, 1111111111, 1234567890, 2000000000, 20000000000LL};
    static const char *const expected[][3] = {
        {"94287082", "46119246", "90693936"},
        {"07081804", "68084774", "25091201"},
        {"14050471", "67062674", "99943326"},
        {"89005924", "91819424", "93441116"},
        {"69279037", "90698825", "38618901"},
        {"65353130", "77737706", "47863826"},
    };
    static const char *const hotp[] = {
        "755224", "287082", "359152", "969429", "338314",
        "254676", "287922", "162583", "399871", "520489",
    };
    totp_diagnostic_result_t result = {0};
    char code[TOTP_CODE_MAX + 1];
    for (unsigned algorithm = 0; algorithm < 3; algorithm++) {
        totp_account_t account = fixture(algorithm, 8);
        for (size_t i = 0; i < sizeof(times) / sizeof(times[0]); i++) {
            if (totp_counter_code(&account, times[i] / 30, code) == TOTP_OK &&
                strcmp(code, expected[i][algorithm]) == 0) {
                result.rfc6238_passed++;
            }
        }
        totp_account_clear(&account);
    }
    totp_account_t account = fixture(TOTP_SHA1, 6);
    for (size_t i = 0; i < sizeof(hotp) / sizeof(hotp[0]); i++) {
        if (totp_counter_code(&account, i, code) == TOTP_OK && strcmp(code, hotp[i]) == 0) {
            result.rfc4226_passed++;
        }
    }
    totp_account_clear(&account);

    static const struct {
        const char *uri;
        totp_result_t expected;
    } cases[] = {
        {"otpauth://totp/Example%3Aalice?secret=MZXW6&issuer=Example", TOTP_OK},
        {"otpauth://totp/a?secret=MY&algorithm=SHA512&digits=8&period=60", TOTP_OK},
        {"otpauth://totp/a?secret=MZ", TOTP_INVALID_INPUT},
        {"otpauth://totp/a?secret=MY&secret=MY", TOTP_INVALID_INPUT},
        {"otpauth://totp/a:b?secret=MY&issuer=c", TOTP_ISSUER_MISMATCH},
        {"otpauth://totp/a?secret=MY&period=0", TOTP_UNSUPPORTED},
        {"otpauth://hotp/a?secret=MY", TOTP_UNSUPPORTED},
        {"otpauth-migration://offline?data=x", TOTP_UNSUPPORTED},
    };
    result.parser_total = sizeof(cases) / sizeof(cases[0]) + 1;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        totp_text_t uri = {cases[i].uri, strlen(cases[i].uri)};
        if (totp_parse_uri(uri, &account) == cases[i].expected) {
            result.parser_passed++;
        }
        totp_account_clear(&account);
    }
    if (totp_parse_manual(TEXT("Example"), TEXT("alice"), TEXT("mz-xw 6==="),
                          TOTP_SHA1, 6, 30, &account) == TOTP_OK &&
        account.secret_length == 3 && memcmp(account.secret, "foo", 3) == 0) {
        result.parser_passed++;
    }
    totp_account_clear(&account);
    return result;
}

totp_result_t totp_diagnostic_live(int64_t utc_seconds, totp_cache_t *cache,
                                   totp_display_t *display)
{
    // Isolated synthetic session for a fixed, publicly known test account.
    // It never changes the application controller or accepts account input.
    app_session_t demo;
    app_session_init(&demo, 0);
    demo.state = APP_STATE_UNLOCKED;
    demo.media = APP_MEDIA_REGISTERED;
    demo.authenticated = true;
    demo.clock_trusted = utc_seconds >= 0;

    totp_account_t account = fixture(TOTP_SHA1, 6);
    totp_result_t result = totp_refresh(&demo, app_session_epoch(&demo), &account, 1,
                                        utc_seconds, cache, display);
    totp_account_clear(&account);
    return result;
}
