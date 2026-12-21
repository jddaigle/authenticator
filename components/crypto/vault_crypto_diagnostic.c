#include "vault_crypto_diagnostic.h"

#include <string.h>
#include "mbedtls/md.h"

static bool mock_root(void *context, const uint8_t *message, size_t length, uint8_t out[32])
{
    return mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                           context, 32, message, length, out) == 0;
}

static bool fixed_nonce(void *context, uint8_t *out, size_t length)
{
    (void)context;
    memset(out, 0, length);
    return true;
}

static bool failed_rng(void *context, uint8_t *out, size_t length)
{
    (void)context;
    memset(out, 0xFF, length);
    return false;
}

static bool failed_root(void *context, const uint8_t *message, size_t length, uint8_t out[32])
{
    (void)context;
    (void)message;
    (void)length;
    memset(out, 0xFF, 32);
    return false;
}

static void check(vault_crypto_test_result_t *tests, bool pass)
{
    tests->total++;
    if (pass) tests->passed++;
}

static bool all_zero(const uint8_t *bytes, size_t length)
{
    for (size_t i = 0; i < length; i++) if (bytes[i]) return false;
    return true;
}

static void derivation_tests(vault_crypto_test_result_t *tests)
{
    // Independent expected values calculated with Python hashlib/hmac.
    static const uint8_t expected_device[32] = {
        0x86,0x1c,0xf3,0x7b,0x60,0x23,0x8b,0x04,0x9f,0x9c,0x4e,0x60,0xd0,0x77,0x4e,0x06,
        0x3a,0xa5,0x1c,0xdf,0x48,0xff,0xde,0x9e,0x1d,0xd6,0xae,0x7b,0xb9,0x02,0x54,0x21,
    };
    static const uint8_t expected_recovery[32] = {
        0x2c,0x03,0x6e,0xff,0x8f,0xb3,0x0b,0x40,0xd0,0xef,0xc1,0x47,0x1a,0x5b,0x73,0xef,
        0x7e,0x35,0x53,0x90,0x1f,0x70,0xe9,0xd4,0x17,0x46,0xb8,0xb1,0xfa,0x3b,0xc8,0x96,
    };
    uint8_t salt[16], vault[16], device[16], root[32], recovery[32], key[32];
    for (unsigned i = 0; i < 16; i++) {
        salt[i] = i;
        vault[i] = i + 16;
        device[i] = i + 32;
    }
    for (unsigned i = 0; i < 32; i++) {
        root[i] = i;
        recovery[i] = i + 64;
    }
    const uint8_t pin[] = "123456";
    check(tests, vault_device_kek(mock_root, root, pin, salt, vault, device, 10000, key) == VAULT_CRYPTO_OK &&
                 memcmp(key, expected_device, 32) == 0);
    check(tests, vault_recovery_kek(recovery, salt, vault, key) == VAULT_CRYPTO_OK &&
                 memcmp(key, expected_recovery, 32) == 0);
    check(tests, vault_device_kek(mock_root, root, pin, salt, vault, device, 1, key) == VAULT_CRYPTO_INVALID &&
                 all_zero(key, 32));
    check(tests, vault_device_kek(failed_root, NULL, pin, salt, vault, device, 10000, key) == VAULT_CRYPTO_UNAVAILABLE &&
                 all_zero(key, 32));
    check(tests, vault_device_kek(mock_root, root, (const uint8_t *)"123457", salt, vault, device, 10000, key) == VAULT_CRYPTO_OK &&
                 memcmp(key, expected_device, 32) != 0);
    root[0] ^= 1;
    check(tests, vault_device_kek(mock_root, root, pin, salt, vault, device, 10000, key) == VAULT_CRYPTO_OK &&
                 memcmp(key, expected_device, 32) != 0);
    recovery[0] ^= 1;
    check(tests, vault_recovery_kek(recovery, salt, vault, key) == VAULT_CRYPTO_OK &&
                 memcmp(key, expected_recovery, 32) != 0);
    vault_crypto_clear(key, sizeof(key));
}

static void aead_tests(vault_crypto_test_result_t *tests)
{
    // AES-256-GCM known-answer fixture: all-zero key, nonce and plaintext.
    static const uint8_t expected_cipher[16] = {
        0xce,0xa7,0x40,0x3d,0x4d,0x60,0x6b,0x6e,0x07,0x4e,0xc5,0xd3,0xba,0xf3,0x9d,0x18,
    };
    static const uint8_t expected_tag[16] = {
        0xd0,0xd1,0xc8,0xa7,0x99,0x99,0x6b,0xf0,0x26,0x5b,0x98,0xb5,0xd4,0x8a,0xb9,0x19,
    };
    uint8_t key[32] = {0}, source[16] = {0}, cipher[16], plain[16], nonce[12], tag[16];
    check(tests, vault_encrypt(fixed_nonce, NULL, key, NULL, 0, source, sizeof(source), cipher, nonce, tag) == VAULT_CRYPTO_OK &&
                 memcmp(cipher, expected_cipher, sizeof(cipher)) == 0 && memcmp(tag, expected_tag, sizeof(tag)) == 0);
    check(tests, vault_decrypt(key, NULL, 0, cipher, sizeof(cipher), nonce, tag, plain) == VAULT_CRYPTO_OK &&
                 memcmp(source, plain, sizeof(plain)) == 0);
    tag[0] ^= 1;
    check(tests, vault_decrypt(key, NULL, 0, cipher, sizeof(cipher), nonce, tag, plain) == VAULT_CRYPTO_AUTH_FAILED &&
                 all_zero(plain, sizeof(plain)));
    tag[0] ^= 1;
    key[0] ^= 1;
    check(tests, vault_decrypt(key, NULL, 0, cipher, sizeof(cipher), nonce, tag, plain) == VAULT_CRYPTO_AUTH_FAILED &&
                 all_zero(plain, sizeof(plain)));
    key[0] ^= 1;
    const uint8_t aad[] = "fixture";
    check(tests, vault_decrypt(key, aad, sizeof(aad), cipher, sizeof(cipher), nonce, tag, plain) == VAULT_CRYPTO_AUTH_FAILED &&
                 all_zero(plain, sizeof(plain)));
    cipher[0] ^= 1;
    check(tests, vault_decrypt(key, NULL, 0, cipher, sizeof(cipher), nonce, tag, plain) == VAULT_CRYPTO_AUTH_FAILED &&
                 all_zero(plain, sizeof(plain)));
    check(tests, vault_encrypt(failed_rng, NULL, key, NULL, 0, source, sizeof(source), cipher, nonce, tag) == VAULT_CRYPTO_UNAVAILABLE &&
                 all_zero(cipher, sizeof(cipher)) && all_zero(nonce, sizeof(nonce)) && all_zero(tag, sizeof(tag)));
}

vault_crypto_test_result_t vault_crypto_selftest(void)
{
    vault_crypto_test_result_t tests = {0};
    derivation_tests(&tests);
    aead_tests(&tests);
    return tests;
}

bool vault_crypto_benchmark(void)
{
    uint8_t public_root[32] = {0}, salt[16] = {0}, id[16] = {0}, key[32];
    const uint8_t pin[] = "123456";
    bool ok = vault_device_kek(mock_root, public_root, pin, salt, id, id,
                               VAULT_PIN_ITERATIONS_TEST, key) == VAULT_CRYPTO_OK;
    vault_crypto_clear(key, sizeof(key));
    return ok;
}
