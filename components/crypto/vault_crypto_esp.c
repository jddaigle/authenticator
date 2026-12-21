#include "vault_crypto_esp.h"

#include "bootloader_random.h"
#include "esp_efuse.h"
#include "esp_hmac.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"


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
