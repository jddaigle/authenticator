#include "vault_crypto_esp.h"
#include "sdkconfig.h"

#include "bootloader_random.h"
#include "esp_efuse.h"
#include "esp_hmac.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "esp_mac.h"
#include "mbedtls/sha256.h"
#include "mbedtls/md.h"
#include <string.h>


// Serialize entropy activation among callers. This firmware leaves ADC and RF
// unused. Future features using those peripherals must coordinate ownership.
static bool entropy_busy;
static portMUX_TYPE entropy_lock = portMUX_INITIALIZER_UNLOCKED;

bool vault_esp_random(void *context, uint8_t *out, size_t length)
{
    (void)context;
    if (!out || length == 0 || length > VAULT_CRYPTO_MAX_PAYLOAD) return false;
    portENTER_CRITICAL(&entropy_lock);
    bool available = !entropy_busy;
    if (available) entropy_busy = true;
    portEXIT_CRITICAL(&entropy_lock);
    if (!available) return false;
    bootloader_random_enable();
    esp_fill_random(out, length);
    bootloader_random_disable();
    portENTER_CRITICAL(&entropy_lock);
    entropy_busy = false;
    portEXIT_CRITICAL(&entropy_lock);
    return true;
}

bool vault_esp_root_available(const vault_esp_root_t *root)
{
    if (!root || root->key_index > 5) return false;
    esp_efuse_block_t block = EFUSE_BLK_KEY0 + root->key_index;
    return esp_efuse_get_key_purpose(block) == ESP_EFUSE_KEY_PURPOSE_HMAC_UP &&
           esp_efuse_get_key_dis_read(block) && esp_efuse_get_key_dis_write(block);
}

bool vault_esp_device_hmac(void *context, const uint8_t *message, size_t length,
                           uint8_t out[VAULT_KEY_BYTES])
{
    const vault_esp_root_t *root = context;
    if (!out) return false;
    if (!message || !length || !vault_esp_root_available(root) ||
        esp_hmac_calculate((hmac_key_id_t)root->key_index, message, length, out) != ESP_OK) {
        vault_crypto_clear(out, VAULT_KEY_BYTES);
        return false;
    }
    return true;
}

bool vault_esp_identity(vault_esp_identity_t *identity)
{
    if (!identity) return false;
    memset(identity, 0, sizeof(*identity));
#ifdef CONFIG_AUTHENTICATOR_TEST_ROOT
    static const char domain[] = "TOTP-TEST-DEVICE-ID-v1";
    identity->test_mode = true;
    identity->available = true;
#else
    static const char domain[] = "TOTP-DEVICE-ID-v1";
    identity->root.key_index = CONFIG_AUTHENTICATOR_HMAC_KEY_INDEX;
    identity->available = vault_esp_root_available(&identity->root);
#endif
    uint8_t input[sizeof(domain) - 1 + 6], digest[32];
    memcpy(input, domain, sizeof(domain) - 1);
    if (esp_efuse_mac_get_default(input + sizeof(domain) - 1) != ESP_OK ||
        mbedtls_sha256(input, sizeof(input), digest, 0) != 0) {
        identity->available = false;
        return false;
    }
    memcpy(identity->id, digest, sizeof(identity->id));
    vault_crypto_clear(digest, sizeof(digest));
    return true;
}

bool vault_esp_identity_hmac(void *context, const uint8_t *message, size_t length,
                             uint8_t out[VAULT_KEY_BYTES])
{
    const vault_esp_identity_t *identity = context;
    if (!identity || !identity->available || !message || !length || !out) return false;
#ifdef CONFIG_AUTHENTICATOR_TEST_ROOT
    static const uint8_t public_fixture[] = "PUBLIC AUTHENTICATOR TEST ROOT v1";
    return identity->test_mode &&
        mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), public_fixture,
                       sizeof(public_fixture) - 1, message, length, out) == 0;
#else
    return vault_esp_device_hmac((void *)&identity->root, message, length, out);
#endif
}
