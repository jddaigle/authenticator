#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    VAULT_KEY_BYTES = 32,
    VAULT_ID_BYTES = 16,
    VAULT_SALT_BYTES = 16,
    VAULT_NONCE_BYTES = 12,
    VAULT_TAG_BYTES = 16,
    VAULT_PIN_BYTES = 6,
    VAULT_PIN_ITERATIONS_MIN = 10000,
    VAULT_PIN_ITERATIONS_MAX = 1000000,
    VAULT_PIN_ITERATIONS_TEST = 100000,
    VAULT_CRYPTO_MAX_PAYLOAD = 512 * 1024,
};

typedef enum {
    VAULT_CRYPTO_OK,
    VAULT_CRYPTO_INVALID,
    VAULT_CRYPTO_UNAVAILABLE,
    VAULT_CRYPTO_AUTH_FAILED,
    VAULT_CRYPTO_FAILED,
} vault_crypto_result_t;

// A provider must report failure if its source is unavailable. Test providers
// are injected explicitly; the target has no software device-root fallback.
typedef bool (*vault_random_fn)(void *context, uint8_t *out, size_t length);
typedef bool (*vault_device_hmac_fn)(void *context, const uint8_t *message,
                                    size_t length, uint8_t out[VAULT_KEY_BYTES]);

void vault_crypto_clear(void *data, size_t length);
vault_crypto_result_t vault_random(vault_random_fn rng, void *context, uint8_t *out, size_t length);

vault_crypto_result_t vault_device_kek(vault_device_hmac_fn root, void *context,
    const uint8_t pin[VAULT_PIN_BYTES], const uint8_t salt[VAULT_SALT_BYTES],
    const uint8_t vault_id[VAULT_ID_BYTES], const uint8_t device_id[VAULT_ID_BYTES],
    uint32_t iterations, uint8_t out[VAULT_KEY_BYTES]);

vault_crypto_result_t vault_recovery_kek(const uint8_t recovery[VAULT_KEY_BYTES],
    const uint8_t salt[VAULT_SALT_BYTES], const uint8_t vault_id[VAULT_ID_BYTES],
    uint8_t out[VAULT_KEY_BYTES]);

// Separate input/output buffers; caller owns storage and capacity. Encryption
// generates a new nonce via the supplied RNG on every call.
vault_crypto_result_t vault_encrypt(vault_random_fn rng, void *context,
    const uint8_t key[VAULT_KEY_BYTES], const uint8_t *aad, size_t aad_length,
    const uint8_t *plain, size_t length, uint8_t *cipher,
    uint8_t nonce[VAULT_NONCE_BYTES], uint8_t tag[VAULT_TAG_BYTES]);

vault_crypto_result_t vault_decrypt(const uint8_t key[VAULT_KEY_BYTES],
    const uint8_t *aad, size_t aad_length, const uint8_t *cipher, size_t length,
    const uint8_t nonce[VAULT_NONCE_BYTES], const uint8_t tag[VAULT_TAG_BYTES],
    uint8_t *plain);

// HKDF-derived HMAC-SHA256 over the exact serialized snapshot prefix.
vault_crypto_result_t vault_manifest_mac(const uint8_t dek[VAULT_KEY_BYTES],
    const uint8_t vault_id[VAULT_ID_BYTES], const uint8_t *data, size_t length,
    uint8_t mac[VAULT_KEY_BYTES]);
bool vault_manifest_equal(const uint8_t a[VAULT_KEY_BYTES], const uint8_t b[VAULT_KEY_BYTES]);
#ifdef __cplusplus
}
#endif
