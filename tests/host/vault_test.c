#include "vault.h"
#include "mbedtls/md.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "vault_vector.h"

static bool rng(void *context, uint8_t *out, size_t length)
{
    unsigned *counter = context;
    memset(out, ++*counter, length);
    return true;
}

static bool fail_rng(void *context, uint8_t *out, size_t length)
{
    (void)context;
    memset(out, 0xff, length);
    return false;
}

static bool root(void *context, const uint8_t *message, size_t length, uint8_t *out)
{
    return mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                           context, 32, message, length, out) == 0;
}

static void assert_zero(const uint8_t *data, size_t length)
{
    for (size_t i = 0; i < length; i++) assert(data[i] == 0);
}

int main(void)
{
    uint8_t root_key[32], recovery_key[32];
    memset(root_key, 0xb1, sizeof(root_key));
    memset(recovery_key, 0xd1, sizeof(recovery_key));
    vault_access_t device = {.type = VAULT_DEVICE, .secret = (const uint8_t *)"123456",
        .iterations = 10000, .root = root, .root_context = root_key};
    memset(device.device_id, 0xa1, sizeof(device.device_id));
    vault_access_t recovery = {.type = VAULT_RECOVERY, .secret = recovery_key};
    vault_account_t account = {.account = {.issuer = "Lab", .account = "user",
        .secret = {1, 2, 3}, .secret_length = 3, .algorithm = TOTP_SHA1, .digits = 6, .period = 30}};
    memset(account.id, 0xc1, sizeof(account.id));
    uint8_t payload[512], opened[512], file[4096], updated[4096], damaged[4096], dek[32], saved_dek[32];
    size_t payload_length, length, updated_length;
    vault_info_t info;
    unsigned counter = 0;
    assert(vault_payload_encode("Test", &account, 1, payload, sizeof(payload), &payload_length) == VAULT_OK);
    assert(vault_create(rng, &counter, &device, &recovery, payload, payload_length,
                        file, sizeof(file), &length) == VAULT_OK);
    assert(length == sizeof(expected_snapshot) && !memcmp(file, expected_snapshot, length));
    assert(vault_open(file, length, &device, dek, opened, sizeof(opened), &info) == VAULT_OK);
    assert(info.sequence == 1 && info.generation == 1 && info.slots == 2);
    assert(vault_device_slot(file, length, device.device_id, &info) == VAULT_OK);
    uint8_t unknown_device[VAULT_ID_BYTES] = {0};
    assert(vault_device_slot(file, length, unknown_device, &info) == VAULT_NO_SLOT);

    assert(!memcmp(opened, payload, payload_length));
    memcpy(saved_dek, dek, sizeof(dek));
    assert(vault_open(file, length, &recovery, dek, opened, sizeof(opened), &info) == VAULT_OK);
    assert(!memcmp(saved_dek, dek, sizeof(dek)));
    char name[TOTP_FIELD_MAX + 1];
    vault_account_t decoded;
    size_t count;
    assert(vault_payload_decode(opened, info.payload_length, name, &decoded, 1, &count) == VAULT_OK);
    assert(count == 1 && !strcmp(name, "Test") && totp_same_identity(&decoded.account, &account.account));
    assert(decoded.account.secret_length == 3 && !memcmp(decoded.account.secret, account.account.secret, 3));

    for (size_t i = 0; i < length; i++) {
        memcpy(damaged, file, length);
        damaged[i] ^= 1;
        assert(vault_open(damaged, length, &recovery, dek, opened, sizeof(opened), &info) != VAULT_OK);
        assert_zero(dek, sizeof(dek));
        assert_zero(opened, sizeof(opened));
    }
    for (size_t i = 0; i < length; i++)
        assert(vault_inspect(file, i, &info) != VAULT_OK);
    memcpy(damaged, file, length);
    damaged[length] = 0;
    assert(vault_inspect(damaged, length + 1, &info) != VAULT_OK);
    memcpy(damaged + 48 + 116 + 4, damaged + 48 + 4, 16);
    assert(vault_inspect(damaged, length, &info) != VAULT_OK);

    recovery_key[0] ^= 1;
    assert(vault_open(file, length, &recovery, dek, opened, sizeof(opened), &info) == VAULT_AUTH_FAILED);
    recovery_key[0] ^= 1;
    root_key[0] ^= 1;
    assert(vault_open(file, length, &device, dek, opened, sizeof(opened), &info) == VAULT_AUTH_FAILED);
    root_key[0] ^= 1;
    assert(vault_open(file, length, &device, dek, opened, 1, &info) == VAULT_CAPACITY);

    // Even a valid manifest cannot substitute for successful payload GCM.
    memcpy(damaged, file, length);
    damaged[296] ^= 1;
    assert(vault_manifest_mac(saved_dek, damaged + 12, damaged, length - 32,
                              damaged + length - 32) == VAULT_CRYPTO_OK);
    assert(vault_open(damaged, length, &recovery, dek, opened, sizeof(opened), &info) == VAULT_INTEGRITY_FAILED);
    assert_zero(opened, sizeof(opened));
    // Authenticated but invalid payload schema must also fail closed.
    uint8_t aad[31] = {0, 1};
    memcpy(aad + 2, file + 12, 16);
    aad[18] = 1;
    memcpy(aad + 19, file + 36, 8);
    memcpy(aad + 27, file + 280, 4);
    memcpy(damaged, file, length);
    payload[0] = 2;
    assert(vault_encrypt(rng, &counter, saved_dek, aad, sizeof(aad), payload, payload_length,
        damaged + 296, damaged + 284, damaged + 296 + payload_length) == VAULT_CRYPTO_OK);
    assert(vault_manifest_mac(saved_dek, damaged + 12, damaged, length - 32,
                              damaged + length - 32) == VAULT_CRYPTO_OK);
    assert(vault_open(damaged, length, &recovery, dek, opened, sizeof(opened), &info) == VAULT_UNSUPPORTED);
    assert_zero(opened, sizeof(opened));
    assert_zero(dek, sizeof(dek));
    payload[0] = 1;

    vault_access_t changed = device;
    changed.secret = (const uint8_t *)"654321";
    assert(vault_open(file, length, &changed, dek, opened, sizeof(opened), &info) == VAULT_AUTH_FAILED);
    assert(vault_set_access(rng, &counter, file, length, saved_dek, &changed,
        updated, sizeof(updated), &updated_length) == VAULT_OK);
    assert(updated_length == length);
    assert(!memcmp(updated + 164, file + 164, length - 164 - 32));
    assert(vault_open(updated, length, &device, dek, opened, sizeof(opened), &info) == VAULT_AUTH_FAILED);
    assert(vault_open(updated, length, &changed, dek, opened, sizeof(opened), &info) == VAULT_OK);
    assert(info.sequence == 2 && info.generation == 1);
    assert(vault_open(updated, length, &recovery, dek, opened, sizeof(opened), &info) == VAULT_OK);

    // Recovery replaces the registered device credential and retains the original recovery key.
    assert(vault_replace_device(rng, &counter, file, length, dek, &changed,
        damaged, sizeof(damaged), &updated_length) == VAULT_OK);
    assert(updated_length == length);
    assert(!memcmp(damaged + 164, file + 164, length - 164 - VAULT_MANIFEST_BYTES));
    assert(vault_open(damaged, length, &device, dek, opened, sizeof(opened), &info) == VAULT_AUTH_FAILED);
    assert(vault_open(damaged, length, &changed, dek, opened, sizeof(opened), &info) == VAULT_OK);
    assert(info.slots == 2 && info.sequence == 2 && info.generation == 1);
    assert(!memcmp(opened, payload, payload_length));

    uint8_t recovered[4096], replacement_root[32];
    memset(replacement_root, 0xb2, sizeof(replacement_root));
    vault_access_t replacement = changed;
    replacement.device_id[0] ^= 1;
    replacement.root_context = replacement_root;
    assert(vault_open(damaged, length, &recovery, dek, opened, sizeof(opened), &info) == VAULT_OK);
    assert(vault_replace_device(rng, &counter, damaged, length, dek, &replacement,
        recovered, sizeof(recovered), &updated_length) == VAULT_OK);
    assert(updated_length == length);
    assert(vault_device_slot(recovered, length, device.device_id, &info) == VAULT_NO_SLOT);
    assert(vault_device_slot(recovered, length, replacement.device_id, &info) == VAULT_OK);
    assert(vault_open(recovered, length, &replacement, dek, opened, sizeof(opened), &info) == VAULT_OK);
    assert(info.slots == 2 && info.sequence == 3 && info.generation == 1);
    assert(!memcmp(opened, payload, payload_length));
    assert(vault_open(recovered, length, &recovery, dek, opened, sizeof(opened), &info) == VAULT_OK);

    // A fresh vault with the same credentials has different slot AAD.
    assert(vault_create(rng, &counter, &device, &recovery, payload, payload_length,
        damaged, sizeof(damaged), &updated_length) == VAULT_OK);
    memcpy(damaged + 164, file + 164, VAULT_SLOT_BYTES);
    assert(vault_open(damaged, updated_length, &recovery, dek, opened, sizeof(opened), &info) == VAULT_AUTH_FAILED);

    changed.device_id[0] ^= 1;
    assert(vault_set_access(rng, &counter, updated, length, saved_dek, &changed,
        damaged, sizeof(damaged), &updated_length) == VAULT_OK);
    assert(updated_length == length + VAULT_SLOT_BYTES);
    assert(!memcmp(damaged + 48, updated + 48, 2 * VAULT_SLOT_BYTES));
    assert(!memcmp(damaged + 396, updated + 280, length - 280 - 32));
    assert(vault_open(damaged, updated_length, &changed, dek, opened, sizeof(opened), &info) == VAULT_OK);
    assert(info.slots == 3 && info.sequence == 3 && info.generation == 1);

    assert(vault_payload_encode("Next", &account, 1, payload, sizeof(payload), &payload_length) == VAULT_OK);
    assert(vault_set_payload(rng, &counter, updated, length, saved_dek, payload, payload_length,
        damaged, sizeof(damaged), &updated_length) == VAULT_OK);
    assert(!memcmp(damaged + 48, updated + 48, 2 * VAULT_SLOT_BYTES));
    assert(memcmp(damaged + 284, updated + 284, 12));
    assert(vault_open(damaged, updated_length, &recovery, dek, opened, sizeof(opened), &info) == VAULT_OK);
    assert(info.sequence == 3 && info.generation == 2 && !memcmp(opened, payload, payload_length));
    assert(vault_open(file, length, &recovery, dek, opened, sizeof(opened), &info) == VAULT_OK);
    assert(info.sequence == 1); // Old authenticated snapshot remains valid.
    assert(vault_create(fail_rng, NULL, &device, &recovery, payload, payload_length,
        damaged, sizeof(damaged), &updated_length) == VAULT_CRYPTO_ERROR && !updated_length);
    assert_zero(damaged, length);
    payload[0] = 2;
    assert(vault_payload_validate(payload, payload_length) == VAULT_UNSUPPORTED);
    payload[0] = 1;
    payload[8 + 21] = 255;
    assert(vault_payload_validate(payload, payload_length) == VAULT_INVALID);
    // Two blank-card initializations need independent random IDs, DEKs and
    // recovery keys even when the user chooses the same PIN.
    uint8_t first_recovery[VAULT_KEY_BYTES], second_recovery[VAULT_KEY_BYTES];
    uint8_t first_id[VAULT_ID_BYTES], second_dek[VAULT_KEY_BYTES];
    assert(vault_random(rng, &counter, first_recovery, sizeof(first_recovery)) == VAULT_CRYPTO_OK);
    assert(vault_random(rng, &counter, second_recovery, sizeof(second_recovery)) == VAULT_CRYPTO_OK);
    vault_access_t first_access = {.type = VAULT_RECOVERY, .secret = first_recovery};
    vault_access_t second_access = {.type = VAULT_RECOVERY, .secret = second_recovery};
    assert(vault_payload_encode("Personal", NULL, 0, payload, sizeof(payload), &payload_length) == VAULT_OK);
    assert(vault_create(rng, &counter, &device, &first_access, payload, payload_length,
        updated, sizeof(updated), &updated_length) == VAULT_OK);
    assert(vault_open(updated, updated_length, &first_access, dek, opened, sizeof(opened), &info) == VAULT_OK);
    memcpy(first_id, info.id, sizeof(first_id));
    size_t other_length;
    assert(vault_create(rng, &counter, &device, &second_access, payload, payload_length,
        damaged, sizeof(damaged), &other_length) == VAULT_OK);
    assert(vault_open(damaged, other_length, &second_access, second_dek, opened, sizeof(opened), &info) == VAULT_OK);
    assert(memcmp(first_id, info.id, sizeof(first_id)) && memcmp(dek, second_dek, sizeof(dek)));
    assert(vault_open(damaged, other_length, &first_access, dek, opened, sizeof(opened), &info) == VAULT_AUTH_FAILED);
    assert(vault_open(damaged, other_length, &device, dek, opened, sizeof(opened), &info) == VAULT_OK);

    // Exercise maximum account count and duplicate stable account IDs.
    vault_account_t *many = calloc(VAULT_MAX_ACCOUNTS, sizeof(*many));
    uint8_t *large = malloc(VAULT_MAX_FILE);
    assert(many && large);
    for (size_t i = 0; i < VAULT_MAX_ACCOUNTS; i++) {
        many[i] = account;
        many[i].id[0] = (uint8_t)i;
        memset(many[i].account.issuer, 'A', TOTP_FIELD_MAX);
        memset(many[i].account.account, 'B', TOTP_FIELD_MAX);
        memset(many[i].account.secret, 0x42, TOTP_SECRET_MAX);
        many[i].account.secret_length = TOTP_SECRET_MAX;
    }
    char max_name[TOTP_FIELD_MAX + 1] = {0};
    memset(max_name, 'N', TOTP_FIELD_MAX);
    assert(vault_payload_encode(max_name, many, VAULT_MAX_ACCOUNTS,
        large, VAULT_MAX_FILE, &payload_length) == VAULT_OK);
    assert(payload_length == 87652);
    assert(vault_payload_decode(large, payload_length, name, many,
        VAULT_MAX_ACCOUNTS, &count) == VAULT_OK && count == VAULT_MAX_ACCOUNTS);
    memcpy(many[1].id, many[0].id, VAULT_ID_BYTES);
    assert(vault_payload_encode(max_name, many, VAULT_MAX_ACCOUNTS,
        large, VAULT_MAX_FILE, &payload_length) == VAULT_INVALID && !payload_length);
    free(many);
    free(large);

    // Exercise every slot through the table limit, preserving the recovery slot.
    memcpy(updated, file, length);
    updated_length = length;
    for (unsigned i = 2; i < VAULT_MAX_SLOTS; i++) {
        changed.device_id[0] = (uint8_t)i;
        size_t next_length;
        assert(vault_set_access(rng, &counter, updated, updated_length, saved_dek, &changed,
            damaged, sizeof(damaged), &next_length) == VAULT_OK);
        memcpy(updated, damaged, next_length);
        updated_length = next_length;
    }
    assert(vault_open(updated, updated_length, &recovery, dek, opened, sizeof(opened), &info) == VAULT_OK);
    assert(info.slots == VAULT_MAX_SLOTS);
    changed.device_id[0] = 0x90;
    size_t rejected_length;
    assert(vault_set_access(rng, &counter, updated, updated_length, saved_dek, &changed,
        damaged, sizeof(damaged), &rejected_length) == VAULT_CAPACITY && !rejected_length);
    puts("PASS: independent V1 snapshot, both credentials, every-byte tampering, truncation, slot/payload updates, rollback, RNG failure");
    return 0;
}
