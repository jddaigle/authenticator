#pragma once
#include "vault_crypto.h"

typedef struct {
    unsigned key_index; // ESP32-S3 HMAC key 0..5
} vault_esp_root_t;

// Call only in the offline firmware with exclusive access to SAR ADC.
// The provider temporarily enables the documented hardware entropy source.
bool vault_esp_random(void *context, uint8_t *out, size_t length);
// Read-only preflight. Never programs an eFuse.
bool vault_esp_root_available(const vault_esp_root_t *root);
bool vault_esp_device_hmac(void *context, const uint8_t *message, size_t length,
                           uint8_t out[VAULT_KEY_BYTES]);

// The device ID is a public lookup hint. In an explicit mock build it uses
// a separate domain, so production slots cannot match mock slots.
typedef struct {
    uint8_t id[VAULT_ID_BYTES];
    vault_esp_root_t root;
    bool available;
    bool test_mode;
} vault_esp_identity_t;

bool vault_esp_identity(vault_esp_identity_t *identity);
bool vault_esp_identity_hmac(void *context, const uint8_t *message, size_t length,
                             uint8_t out[VAULT_KEY_BYTES]);
