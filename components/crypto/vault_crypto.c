#include "vault_crypto.h"

#include <string.h>
#include "mbedtls/gcm.h"
#include "mbedtls/constant_time.h"
#include "mbedtls/hkdf.h"
#include "mbedtls/md.h"
#include "mbedtls/pkcs5.h"
#include "mbedtls/platform_util.h"

void vault_crypto_clear(void *data, size_t length)
{
    if (data && length) mbedtls_platform_zeroize(data, length);
}

vault_crypto_result_t vault_random(vault_random_fn rng, void *context, uint8_t *out, size_t length)
{
    if (!out || length == 0 || length > VAULT_CRYPTO_MAX_PAYLOAD) return VAULT_CRYPTO_INVALID;
    if (!rng || !rng(context, out, length)) {
        vault_crypto_clear(out, length);
        return VAULT_CRYPTO_UNAVAILABLE;
    }
    return VAULT_CRYPTO_OK;
}

static int derive(const uint8_t input[VAULT_KEY_BYTES], const uint8_t salt[VAULT_SALT_BYTES],
                  const uint8_t *info, size_t info_length, uint8_t out[VAULT_KEY_BYTES])
{
    return mbedtls_hkdf(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), salt, VAULT_SALT_BYTES,
                        input, VAULT_KEY_BYTES, info, info_length, out, VAULT_KEY_BYTES);
}

vault_crypto_result_t vault_device_kek(vault_device_hmac_fn root, void *context,
    const uint8_t pin[VAULT_PIN_BYTES], const uint8_t salt[VAULT_SALT_BYTES],
    const uint8_t vault_id[VAULT_ID_BYTES], const uint8_t device_id[VAULT_ID_BYTES],
    uint32_t iterations, uint8_t out[VAULT_KEY_BYTES])
{
    if (!out) return VAULT_CRYPTO_INVALID;
    vault_crypto_clear(out, VAULT_KEY_BYTES);
    if (!pin || !salt || !vault_id || !device_id ||
        iterations < VAULT_PIN_ITERATIONS_MIN || iterations > VAULT_PIN_ITERATIONS_MAX) {
        return VAULT_CRYPTO_INVALID;
    }
    for (size_t i = 0; i < VAULT_PIN_BYTES; i++) {
        if (pin[i] < '0' || pin[i] > '9') return VAULT_CRYPTO_INVALID;
    }
    if (!root) return VAULT_CRYPTO_UNAVAILABLE;

    static const char device_domain[] = "TOTP-DEVICE-KEK-v1";
    static const char wrap_domain[] = "TOTP-WRAP-DEVICE-v1";
    uint8_t message[sizeof(device_domain) - 1 + 3 * VAULT_ID_BYTES + VAULT_KEY_BYTES];
    uint8_t info[sizeof(wrap_domain) - 1 + 2 * VAULT_ID_BYTES];
    uint8_t factor[VAULT_KEY_BYTES];
    size_t offset = sizeof(device_domain) - 1;
    memcpy(message, device_domain, offset);
    memcpy(message + offset, vault_id, VAULT_ID_BYTES);
    offset += VAULT_ID_BYTES;
    memcpy(message + offset, salt, VAULT_SALT_BYTES);
    offset += VAULT_SALT_BYTES;
    memcpy(message + offset, device_id, VAULT_ID_BYTES);
    offset += VAULT_ID_BYTES;

    vault_crypto_result_t result = VAULT_CRYPTO_FAILED;
    if (mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256, pin, VAULT_PIN_BYTES,
                                    salt, VAULT_SALT_BYTES, iterations,
                                    VAULT_KEY_BYTES, message + offset) != 0) {
        goto cleanup;
    }
    if (!root(context, message, sizeof(message), factor)) {
        result = VAULT_CRYPTO_UNAVAILABLE;
        goto cleanup;
    }
    memcpy(info, wrap_domain, sizeof(wrap_domain) - 1);
    memcpy(info + sizeof(wrap_domain) - 1, vault_id, VAULT_ID_BYTES);
    memcpy(info + sizeof(wrap_domain) - 1 + VAULT_ID_BYTES, device_id, VAULT_ID_BYTES);
    if (derive(factor, salt, info, sizeof(info), out) == 0) result = VAULT_CRYPTO_OK;
cleanup:
    vault_crypto_clear(message, sizeof(message));
    vault_crypto_clear(factor, sizeof(factor));
    vault_crypto_clear(info, sizeof(info));
    if (result != VAULT_CRYPTO_OK) vault_crypto_clear(out, VAULT_KEY_BYTES);
    return result;
}

vault_crypto_result_t vault_recovery_kek(const uint8_t recovery[VAULT_KEY_BYTES],
    const uint8_t salt[VAULT_SALT_BYTES], const uint8_t vault_id[VAULT_ID_BYTES],
    uint8_t out[VAULT_KEY_BYTES])
{
    if (!out) return VAULT_CRYPTO_INVALID;
    vault_crypto_clear(out, VAULT_KEY_BYTES);
    if (!recovery || !salt || !vault_id) return VAULT_CRYPTO_INVALID;
    static const char domain[] = "TOTP-WRAP-RECOVERY-v1";
    uint8_t info[sizeof(domain) - 1 + VAULT_ID_BYTES];
    memcpy(info, domain, sizeof(domain) - 1);
    memcpy(info + sizeof(domain) - 1, vault_id, VAULT_ID_BYTES);
    if (derive(recovery, salt, info, sizeof(info), out) != 0) {
        vault_crypto_clear(out, VAULT_KEY_BYTES);
        return VAULT_CRYPTO_FAILED;
    }
    return VAULT_CRYPTO_OK;
}

static bool valid_aead(const uint8_t *key, const uint8_t *aad, size_t aad_length,
                       const uint8_t *input, size_t length, const uint8_t *output,
                       const uint8_t *nonce, const uint8_t *tag)
{
    return key && (aad || !aad_length) && aad_length <= VAULT_CRYPTO_MAX_PAYLOAD &&
           input && output && input != output && nonce && tag &&
           length > 0 && length <= VAULT_CRYPTO_MAX_PAYLOAD;
}

vault_crypto_result_t vault_encrypt(vault_random_fn rng, void *context,
    const uint8_t key[VAULT_KEY_BYTES], const uint8_t *aad, size_t aad_length,
    const uint8_t *plain, size_t length, uint8_t *cipher,
    uint8_t nonce[VAULT_NONCE_BYTES], uint8_t tag[VAULT_TAG_BYTES])
{
    if (!valid_aead(key, aad, aad_length, plain, length, cipher, nonce, tag)) return VAULT_CRYPTO_INVALID;
    vault_crypto_result_t result = vault_random(rng, context, nonce, VAULT_NONCE_BYTES);
    if (result == VAULT_CRYPTO_OK) {
        mbedtls_gcm_context gcm;
        mbedtls_gcm_init(&gcm);
        int err = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 256);
        if (err == 0) {
            err = mbedtls_gcm_crypt_and_tag(&gcm, MBEDTLS_GCM_ENCRYPT, length,
                nonce, VAULT_NONCE_BYTES, aad, aad_length, plain, cipher, VAULT_TAG_BYTES, tag);
        }
        mbedtls_gcm_free(&gcm);
        if (err != 0) result = VAULT_CRYPTO_FAILED;
    }
    if (result != VAULT_CRYPTO_OK) {
        vault_crypto_clear(cipher, length);
        vault_crypto_clear(nonce, VAULT_NONCE_BYTES);
        vault_crypto_clear(tag, VAULT_TAG_BYTES);
    }
    return result;
}

vault_crypto_result_t vault_decrypt(const uint8_t key[VAULT_KEY_BYTES],
    const uint8_t *aad, size_t aad_length, const uint8_t *cipher, size_t length,
    const uint8_t nonce[VAULT_NONCE_BYTES], const uint8_t tag[VAULT_TAG_BYTES],
    uint8_t *plain)
{
    if (!valid_aead(key, aad, aad_length, cipher, length, plain, nonce, tag)) {
        if (length <= VAULT_CRYPTO_MAX_PAYLOAD) vault_crypto_clear(plain, length);
        return VAULT_CRYPTO_INVALID;
    }
    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    int err = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 256);
    if (err == 0) {
        err = mbedtls_gcm_auth_decrypt(&gcm, length, nonce, VAULT_NONCE_BYTES,
                                      aad, aad_length, tag, VAULT_TAG_BYTES, cipher, plain);
    }
    mbedtls_gcm_free(&gcm);
    if (err != 0) {
        vault_crypto_clear(plain, length);
        return err == MBEDTLS_ERR_GCM_AUTH_FAILED ? VAULT_CRYPTO_AUTH_FAILED : VAULT_CRYPTO_FAILED;
    }
    return VAULT_CRYPTO_OK;
}

vault_crypto_result_t vault_manifest_mac(const uint8_t dek[VAULT_KEY_BYTES],
    const uint8_t vault_id[VAULT_ID_BYTES], const uint8_t *data, size_t length,
    uint8_t mac[VAULT_KEY_BYTES])
{
    static const uint8_t domain[] = "TOTP-MANIFEST-v1";
    uint8_t key[VAULT_KEY_BYTES];
    if (!mac) return VAULT_CRYPTO_INVALID;
    vault_crypto_clear(mac, VAULT_KEY_BYTES);
    if (!dek || !vault_id || !data || !length || length > VAULT_CRYPTO_MAX_PAYLOAD)
        return VAULT_CRYPTO_INVALID;
    int err = derive(dek, vault_id, domain, sizeof(domain) - 1, key);
    if (!err) err = mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                                   key, sizeof(key), data, length, mac);
    vault_crypto_clear(key, sizeof(key));
    if (err) vault_crypto_clear(mac, VAULT_KEY_BYTES);
    return err ? VAULT_CRYPTO_FAILED : VAULT_CRYPTO_OK;
}

bool vault_manifest_equal(const uint8_t a[VAULT_KEY_BYTES], const uint8_t b[VAULT_KEY_BYTES])
{
    return mbedtls_ct_memcmp(a, b, VAULT_KEY_BYTES) == 0;
}
