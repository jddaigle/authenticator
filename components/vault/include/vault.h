#pragma once

#include "vault_crypto.h"
#include "totp.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    VAULT_MAX_FILE = 512 * 1024,
    VAULT_MAX_SLOTS = 16,
    VAULT_MAX_ACCOUNTS = 256,
    VAULT_MAX_SCHEMA_BYTES = 4 + TOTP_FIELD_MAX + VAULT_MAX_ACCOUNTS *
        (22 + 2 * TOTP_FIELD_MAX + TOTP_SECRET_MAX),
    VAULT_HEADER_BYTES = 48,
    VAULT_SLOT_BYTES = 116,
    VAULT_MANIFEST_BYTES = 32,
};

typedef enum {
    VAULT_OK,
    VAULT_INVALID,
    VAULT_UNSUPPORTED,
    VAULT_NO_SLOT,
    VAULT_AUTH_FAILED,
    VAULT_INTEGRITY_FAILED, // Slot opened, but authenticated snapshot failed.
    VAULT_CAPACITY,
    VAULT_CRYPTO_ERROR,
} vault_result_t;

typedef enum {
    VAULT_DEVICE = 1,
    VAULT_RECOVERY = 2,
} vault_slot_type_t;

typedef struct {
    vault_slot_type_t type;
    uint8_t device_id[VAULT_ID_BYTES];
    const uint8_t *secret; // Six ASCII PIN digits or 32 recovery-key bytes.
    uint32_t iterations;   // Zero for recovery.
    vault_device_hmac_fn root;
    void *root_context;
} vault_access_t;

typedef struct {
    uint8_t id[VAULT_ID_BYTES];
    totp_account_t account;
} vault_account_t;

typedef struct {
    uint8_t id[VAULT_ID_BYTES];
    uint64_t sequence;
    uint64_t generation;
    size_t payload_length;
    unsigned slots;
} vault_info_t;

// Payload buffers contain sensitive data. Caller owns and clears them.
// All buffers in this API must be disjoint, including input and output files.
vault_result_t vault_payload_encode(const char *name, const vault_account_t *accounts,
    size_t count, uint8_t *out, size_t capacity, size_t *length);
vault_result_t vault_payload_decode(const uint8_t *data, size_t length,
    char name[TOTP_FIELD_MAX + 1], vault_account_t *accounts, size_t capacity, size_t *count);
vault_result_t vault_payload_summary(const uint8_t *data, size_t length, size_t *count);
vault_result_t vault_payload_validate(const uint8_t *data, size_t length);

// Inspection yields untrusted metadata for allocation and credential selection only.
vault_result_t vault_inspect(const uint8_t *file, size_t length, vault_info_t *info);

// Unauthenticated device-slot lookup for mount classification only.
vault_result_t vault_device_slot(const uint8_t *file, size_t length,
    const uint8_t device_id[VAULT_ID_BYTES], vault_info_t *info);

// Create requires a device and recovery credential. Recovery key generation
// and presentation are caller responsibilities. DEK is generated internally.
vault_result_t vault_create(vault_random_fn rng, void *context,
    const vault_access_t *device, const vault_access_t *recovery,
    const uint8_t *payload, size_t payload_length, uint8_t *out, size_t capacity, size_t *written);

// Unwrap, authenticate the complete file, decrypt and validate its payload.
// On failure, DEK and plaintext output are cleared. Caller clears both on lock.
vault_result_t vault_open(const uint8_t *file, size_t length, const vault_access_t *access,
    uint8_t dek[VAULT_KEY_BYTES], uint8_t *payload, size_t capacity, vault_info_t *info);

// Open a snapshot using an already authenticated session DEK. Returns only
// authenticated, schema-validated plaintext. Caller clears it on completion.
vault_result_t vault_open_dek(const uint8_t *file, size_t length,
    const uint8_t dek[VAULT_KEY_BYTES], uint8_t *payload, size_t capacity, vault_info_t *info);

// Authenticate a snapshot using an already unlocked DEK. The scratch plaintext
// is cleared before returning, even on success. No records are returned.
vault_result_t vault_verify(const uint8_t *file, size_t length,
    const uint8_t dek[VAULT_KEY_BYTES], uint8_t *scratch, size_t capacity,
    vault_info_t *info);

// Edits require the DEK obtained from a successful open. Outputs are complete
// candidate snapshots for the eventual transactional storage layer.
vault_result_t vault_set_access(vault_random_fn rng, void *context,
    const uint8_t *file, size_t length, const uint8_t dek[VAULT_KEY_BYTES],
    const vault_access_t *access, uint8_t *out, size_t capacity, size_t *written);
// Replace the sole device credential of a single-device vault in place.
vault_result_t vault_replace_device(vault_random_fn rng, void *context,
    const uint8_t *file, size_t length, const uint8_t dek[VAULT_KEY_BYTES],
    const vault_access_t *access, uint8_t *out, size_t capacity, size_t *written);
vault_result_t vault_set_payload(vault_random_fn rng, void *context,
    const uint8_t *file, size_t length, const uint8_t dek[VAULT_KEY_BYTES],
    const uint8_t *payload, size_t payload_length, uint8_t *out, size_t capacity, size_t *written);

#ifdef __cplusplus
}
#endif
