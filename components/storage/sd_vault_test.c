#include "sd_vault_test.h"
#include "vault_crypto_esp.h"

#include <stdlib.h>
#include <string.h>

enum { TEST_FILE_CAPACITY = 1024, TEST_PLAIN_CAPACITY = 128 };

// Synthetic root for this disposable diagnostic only.
static bool test_root(void *context, const uint8_t *message, size_t length, uint8_t *key)
{
    (void)context;
    (void)message;
    (void)length;
    memset(key, 0x36, VAULT_KEY_BYTES);
    return true;
}

typedef struct {
    uint8_t first[TEST_FILE_CAPACITY];
    uint8_t next[TEST_FILE_CAPACITY];
    uint8_t readback[TEST_FILE_CAPACITY];
    uint8_t plain[TEST_PLAIN_CAPACITY];
    uint8_t payload[TEST_PLAIN_CAPACITY];
} test_buffers_t;

vault_repo_result_t sd_vault_test(const vault_repository_t *repo)
{
    test_buffers_t *buffers = calloc(1, sizeof(*buffers));
    if (!buffers) return VAULT_REPO_CAPACITY;
    vault_repo_workspace_t workspace = {
        .file = buffers->readback, .file_capacity = sizeof(buffers->readback),
        .plain = buffers->plain, .plain_capacity = sizeof(buffers->plain),
    };
    uint8_t dek[VAULT_KEY_BYTES], recovery_key[VAULT_KEY_BYTES];
    vault_access_t device = {
        .type = VAULT_DEVICE, .device_id = {1}, .secret = (const uint8_t *)"123456",
        .iterations = VAULT_PIN_ITERATIONS_MIN, .root = test_root,
    };
    vault_access_t recovery = {.type = VAULT_RECOVERY, .secret = recovery_key};
    size_t payload_length, first_length, next_length;
    vault_info_t info;
    vault_repo_inventory_t inventory;
    vault_repo_result_t result = VAULT_REPO_INVALID;
    if (vault_random(vault_esp_random, NULL, recovery_key, sizeof(recovery_key)) != VAULT_CRYPTO_OK ||
        vault_payload_encode("Diagnostic", NULL, 0, buffers->payload, sizeof(buffers->payload),
                             &payload_length) != VAULT_OK ||
        vault_create(vault_esp_random, NULL, &device, &recovery, buffers->payload, payload_length,
                     buffers->first, sizeof(buffers->first), &first_length) != VAULT_OK ||
        vault_open(buffers->first, first_length, &recovery, dek, buffers->plain,
                   sizeof(buffers->plain), &info) != VAULT_OK) goto cleanup;
    result = vault_repo_save(repo, &workspace, dek, buffers->first, first_length, NULL);
    if (result != VAULT_REPO_OK) goto cleanup;
    if (vault_payload_encode("Updated", NULL, 0, buffers->payload, sizeof(buffers->payload),
                             &payload_length) != VAULT_OK ||
        vault_set_payload(vault_esp_random, NULL, buffers->first, first_length, dek,
                          buffers->payload, payload_length, buffers->next, sizeof(buffers->next),
                          &next_length) != VAULT_OK) {
        result = VAULT_REPO_INVALID;
        goto cleanup;
    }
    const uint8_t *first_mac = buffers->first + first_length - VAULT_MANIFEST_BYTES;
    result = vault_repo_save(repo, &workspace, dek, buffers->next, next_length, first_mac);
    if (result != VAULT_REPO_OK) goto cleanup;
    result = vault_repo_scan(repo, &workspace, dek, &inventory);
    if (result != VAULT_REPO_OK) goto cleanup;
    if (inventory.files[VAULT_FILE_CURRENT].state != VAULT_ARTIFACT_VERIFIED ||
        inventory.files[VAULT_FILE_CURRENT].info.sequence != 2 ||
        inventory.files[VAULT_FILE_BACKUP].state != VAULT_ARTIFACT_VERIFIED ||
        inventory.files[VAULT_FILE_BACKUP].info.sequence != 1 ||
        inventory.files[VAULT_FILE_TEMP].state != VAULT_ARTIFACT_ABSENT) {
        result = VAULT_REPO_INVALID;
        goto cleanup;
    }
    result = vault_repo_restore(repo, &workspace, dek, VAULT_FILE_BACKUP, first_mac);
    if (result != VAULT_REPO_OK) goto cleanup;
    result = vault_repo_scan(repo, &workspace, dek, &inventory);
    if (result == VAULT_REPO_OK &&
        (inventory.files[VAULT_FILE_CURRENT].state != VAULT_ARTIFACT_VERIFIED ||
         inventory.files[VAULT_FILE_CURRENT].info.sequence != 1 ||
         inventory.files[VAULT_FILE_BACKUP].state != VAULT_ARTIFACT_VERIFIED ||
         inventory.files[VAULT_FILE_BACKUP].info.sequence != 2 ||
         inventory.files[VAULT_FILE_TEMP].state != VAULT_ARTIFACT_ABSENT)) result = VAULT_REPO_INVALID;
cleanup:
    vault_crypto_clear(dek, sizeof(dek));
    vault_crypto_clear(recovery_key, sizeof(recovery_key));
    vault_crypto_clear(buffers, sizeof(*buffers));
    free(buffers);
    return result;
}
