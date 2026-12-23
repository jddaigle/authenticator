#include "vault.h"
#include "vault_bytes.h"

#include <string.h>

enum {
    H_VERSION = 8, H_LENGTH = 10, H_ID = 12, H_SEQUENCE = 28,
    H_GENERATION = 36, H_COUNT = 44, H_RESERVED = 46,
    S_TYPE = 0, S_KDF = 1, S_RESERVED = 2, S_ID = 4, S_DEVICE = 20,
    S_ITERATIONS = 36, S_SALT = 40, S_NONCE = 56, S_CIPHER = 68, S_TAG = 100,
    P_LENGTH = 0, P_NONCE = 4, P_CIPHER = 16,
    PAYLOAD_OVERHEAD = P_CIPHER + VAULT_TAG_BYTES + VAULT_MANIFEST_BYTES,
};
static const uint8_t magic[8] = {'T','O','T','P','V','L','T',0};
static const uint8_t zero_id[VAULT_ID_BYTES];

static bool valid_iterations(uint32_t value)
{
    return value >= VAULT_PIN_ITERATIONS_MIN && value <= VAULT_PIN_ITERATIONS_MAX;
}

static bool valid_access(const vault_access_t *access)
{
    if (!access || !access->secret) return false;
    if (access->type == VAULT_DEVICE)
        return access->root && memcmp(access->device_id, zero_id, VAULT_ID_BYTES) != 0;
    return access->type == VAULT_RECOVERY;
}

static const uint8_t *slot_at(const uint8_t *file, unsigned index)
{
    return file + VAULT_HEADER_BYTES + index * VAULT_SLOT_BYTES;
}

static size_t payload_offset(unsigned slots)
{
    return VAULT_HEADER_BYTES + slots * VAULT_SLOT_BYTES;
}

static size_t snapshot_length(unsigned slots, size_t payload_length)
{
    return payload_offset(slots) + PAYLOAD_OVERHEAD + payload_length;
}

vault_result_t vault_inspect(const uint8_t *file, size_t length, vault_info_t *info)
{
    if (!info) return VAULT_INVALID;
    memset(info, 0, sizeof(*info));
    if (!file || length < snapshot_length(2, 4) || length > VAULT_MAX_FILE ||
        memcmp(file, magic, sizeof(magic)) != 0) return VAULT_INVALID;
    if (read_be(file + H_VERSION, 2) != 1) return VAULT_UNSUPPORTED;
    unsigned slots = (unsigned)read_be(file + H_COUNT, 2);
    uint64_t sequence = read_be(file + H_SEQUENCE, 8);
    uint64_t generation = read_be(file + H_GENERATION, 8);
    if (slots < 2 || slots > VAULT_MAX_SLOTS || !generation || sequence < generation ||
        read_be(file + H_LENGTH, 2) != payload_offset(slots) ||
        read_be(file + H_RESERVED, 2) || length < snapshot_length(slots, 4)) return VAULT_INVALID;
    unsigned recovery_count = 0;
    for (unsigned i = 0; i < slots; i++) {
        const uint8_t *slot = slot_at(file, i);
        uint32_t iterations = (uint32_t)read_be(slot + S_ITERATIONS, 4);
        if (read_be(slot + S_RESERVED, 2)) return VAULT_INVALID;
        if (slot[S_TYPE] == VAULT_DEVICE) {
            if (slot[S_KDF] != 1 || !valid_iterations(iterations) ||
                !memcmp(slot + S_DEVICE, zero_id, VAULT_ID_BYTES)) return VAULT_INVALID;
        } else if (slot[S_TYPE] == VAULT_RECOVERY) {
            if (slot[S_KDF] != 2 || iterations ||
                memcmp(slot + S_DEVICE, zero_id, VAULT_ID_BYTES)) return VAULT_INVALID;
            recovery_count++;
        } else return VAULT_UNSUPPORTED;
        for (unsigned j = 0; j < i; j++) {
            const uint8_t *previous = slot_at(file, j);
            if (!memcmp(slot + S_ID, previous + S_ID, VAULT_ID_BYTES) ||
                (slot[S_TYPE] == VAULT_DEVICE && previous[S_TYPE] == VAULT_DEVICE &&
                 !memcmp(slot + S_DEVICE, previous + S_DEVICE, VAULT_ID_BYTES))) return VAULT_INVALID;
        }
    }
    if (recovery_count != 1) return VAULT_INVALID;
    size_t payload_length = (size_t)read_be(file + payload_offset(slots), 4);
    if (payload_length < 4 || payload_length > VAULT_MAX_SCHEMA_BYTES ||
        snapshot_length(slots, payload_length) != length) return VAULT_INVALID;
    memcpy(info->id, file + H_ID, VAULT_ID_BYTES);
    info->sequence = sequence;
    info->generation = generation;
    info->slots = slots;
    info->payload_length = payload_length;
    return VAULT_OK;
}

static vault_result_t crypto_result(vault_crypto_result_t result)
{
    if (result == VAULT_CRYPTO_OK) return VAULT_OK;
    if (result == VAULT_CRYPTO_AUTH_FAILED) return VAULT_AUTH_FAILED;
    if (result == VAULT_CRYPTO_INVALID) return VAULT_INVALID;
    return VAULT_CRYPTO_ERROR;
}

static vault_result_t derive_slot(const vault_access_t *access, const uint8_t *slot,
                                  const uint8_t *id, uint8_t *key)
{
    if (access->type == VAULT_DEVICE)
        return crypto_result(vault_device_kek(access->root, access->root_context,
            access->secret, slot + S_SALT, id, slot + S_DEVICE,
            (uint32_t)read_be(slot + S_ITERATIONS, 4), key));
    return crypto_result(vault_recovery_kek(access->secret, slot + S_SALT, id, key));
}

enum { SLOT_AAD_BYTES = 2 + VAULT_ID_BYTES + S_NONCE,
       PAYLOAD_AAD_BYTES = 2 + VAULT_ID_BYTES + 1 + 8 + 4 };

static void slot_aad(uint8_t *aad, const uint8_t *file, const uint8_t *slot)
{
    memcpy(aad, file + H_VERSION, 2);
    memcpy(aad + 2, file + H_ID, VAULT_ID_BYTES);
    memcpy(aad + 2 + VAULT_ID_BYTES, slot, S_NONCE);
}

static void payload_aad(uint8_t *aad, const uint8_t *file, const uint8_t *payload)
{
    memcpy(aad, file + H_VERSION, 2);
    memcpy(aad + 2, file + H_ID, VAULT_ID_BYTES);
    aad[18] = 1;
    memcpy(aad + 19, file + H_GENERATION, 8);
    memcpy(aad + 27, payload + P_LENGTH, 4);
}

static unsigned find_slot(const uint8_t *file, unsigned slots, const vault_access_t *access)
{
    for (unsigned i = 0; i < slots; i++) {
        const uint8_t *slot = slot_at(file, i);
        if (slot[S_TYPE] == access->type &&
            (access->type == VAULT_RECOVERY ||
             !memcmp(slot + S_DEVICE, access->device_id, VAULT_ID_BYTES))) return i;
    }
    return slots;
}

vault_result_t vault_device_slot(const uint8_t *file, size_t length,
    const uint8_t device_id[VAULT_ID_BYTES], vault_info_t *info)
{
    if (!device_id) return VAULT_INVALID;
    vault_result_t result = vault_inspect(file, length, info);
    if (result != VAULT_OK) return result;
    vault_access_t lookup = {.type = VAULT_DEVICE};
    memcpy(lookup.device_id, device_id, VAULT_ID_BYTES);
    return find_slot(file, info->slots, &lookup) < info->slots ? VAULT_OK : VAULT_NO_SLOT;
}

static vault_result_t wrap_slot(vault_random_fn rng, void *context, uint8_t *file,
    unsigned index, const vault_access_t *access, const uint8_t *dek)
{
    if (!valid_access(access) ||
        (access->type == VAULT_DEVICE && !valid_iterations(access->iterations)) ||
        (access->type == VAULT_RECOVERY && access->iterations)) return VAULT_INVALID;
    uint8_t *slot = file + payload_offset(index);
    memset(slot, 0, VAULT_SLOT_BYTES);
    slot[S_TYPE] = (uint8_t)access->type;
    slot[S_KDF] = (uint8_t)access->type;
    if (access->type == VAULT_DEVICE) memcpy(slot + S_DEVICE, access->device_id, VAULT_ID_BYTES);
    write_be(slot + S_ITERATIONS, 4, access->iterations);
    vault_result_t result = crypto_result(vault_random(rng, context, slot + S_ID, VAULT_ID_BYTES));
    if (result == VAULT_OK)
        result = crypto_result(vault_random(rng, context, slot + S_SALT, VAULT_SALT_BYTES));
    uint8_t key[VAULT_KEY_BYTES], aad[SLOT_AAD_BYTES];
    if (result == VAULT_OK) result = derive_slot(access, slot, file + H_ID, key);
    if (result == VAULT_OK) {
        slot_aad(aad, file, slot);
        result = crypto_result(vault_encrypt(rng, context, key, aad, sizeof(aad),
            dek, VAULT_KEY_BYTES, slot + S_CIPHER, slot + S_NONCE, slot + S_TAG));
    }
    vault_crypto_clear(key, sizeof(key));
    return result;
}

static vault_result_t authenticate(const uint8_t *file, size_t length, const uint8_t *dek)
{
    uint8_t mac[VAULT_MANIFEST_BYTES];
    vault_result_t result = crypto_result(vault_manifest_mac(dek, file + H_ID,
        file, length - sizeof(mac), mac));
    if (result == VAULT_OK && !vault_manifest_equal(mac, file + length - sizeof(mac)))
        result = VAULT_AUTH_FAILED;
    vault_crypto_clear(mac, sizeof(mac));
    return result;
}

static vault_result_t seal(uint8_t *file, size_t length, const uint8_t *dek, size_t *written)
{
    vault_info_t info;
    vault_result_t result = vault_inspect(file, length, &info);
    if (result == VAULT_OK)
        result = crypto_result(vault_manifest_mac(dek, file + H_ID, file,
            length - VAULT_MANIFEST_BYTES, file + length - VAULT_MANIFEST_BYTES));
    if (result == VAULT_OK) *written = length;
    else vault_crypto_clear(file, length);
    return result;
}

static vault_result_t encrypt_payload(vault_random_fn rng, void *context, uint8_t *file,
    unsigned slots, const uint8_t *dek, const uint8_t *plain, size_t length)
{
    uint8_t *payload = file + payload_offset(slots);
    write_be(payload + P_LENGTH, 4, length);
    uint8_t aad[PAYLOAD_AAD_BYTES];
    payload_aad(aad, file, payload);
    return crypto_result(vault_encrypt(rng, context, dek, aad, sizeof(aad), plain, length,
        payload + P_CIPHER, payload + P_NONCE, payload + P_CIPHER + length));
}

static vault_result_t verify_payload(const uint8_t *file, size_t length,
    const uint8_t *dek, uint8_t *payload, const vault_info_t *parsed)
{
    vault_result_t result = authenticate(file, length, dek);
    if (result == VAULT_OK) {
        const uint8_t *encrypted = file + payload_offset(parsed->slots);
        uint8_t data_aad[PAYLOAD_AAD_BYTES];
        payload_aad(data_aad, file, encrypted);
        result = crypto_result(vault_decrypt(dek, data_aad, sizeof(data_aad),
            encrypted + P_CIPHER, parsed->payload_length, encrypted + P_NONCE,
            encrypted + P_CIPHER + parsed->payload_length, payload));
    }
    if (result == VAULT_OK) result = vault_payload_validate(payload, parsed->payload_length);
    return result;
}

vault_result_t vault_open_dek(const uint8_t *file, size_t length,
    const uint8_t dek[VAULT_KEY_BYTES], uint8_t *payload, size_t capacity, vault_info_t *info)
{
    if (!dek || !payload || !info || capacity > VAULT_MAX_FILE) return VAULT_INVALID;
    memset(info, 0, sizeof(*info));
    vault_info_t parsed;
    vault_result_t result = vault_inspect(file, length, &parsed);
    if (result == VAULT_OK && parsed.payload_length > capacity) result = VAULT_CAPACITY;
    if (result == VAULT_OK) result = verify_payload(file, length, dek, payload, &parsed);
    if (result == VAULT_OK) *info = parsed;
    else vault_crypto_clear(payload, capacity);
    return result;
}

vault_result_t vault_verify(const uint8_t *file, size_t length,
    const uint8_t dek[VAULT_KEY_BYTES], uint8_t *scratch, size_t capacity,
    vault_info_t *info)
{
    vault_result_t result = vault_open_dek(file, length, dek, scratch, capacity, info);
    if (scratch && capacity <= VAULT_MAX_FILE) vault_crypto_clear(scratch, capacity);
    return result;
}

vault_result_t vault_open(const uint8_t *file, size_t length, const vault_access_t *access,
    uint8_t dek[VAULT_KEY_BYTES], uint8_t *payload, size_t capacity, vault_info_t *info)
{
    if (!dek || !payload || !info || capacity > VAULT_MAX_FILE) return VAULT_INVALID;
    vault_crypto_clear(dek, VAULT_KEY_BYTES);
    vault_crypto_clear(payload, capacity);
    memset(info, 0, sizeof(*info));
    vault_info_t parsed;
    vault_result_t result = vault_inspect(file, length, &parsed);
    if (result != VAULT_OK) return result;
    if (!valid_access(access)) return VAULT_INVALID;
    if (capacity < parsed.payload_length) return VAULT_CAPACITY;
    unsigned index = find_slot(file, parsed.slots, access);
    if (index == parsed.slots) return VAULT_NO_SLOT;
    const uint8_t *slot = slot_at(file, index);
    uint8_t key[VAULT_KEY_BYTES], aad[SLOT_AAD_BYTES];
    result = derive_slot(access, slot, parsed.id, key);
    if (result == VAULT_OK) {
        slot_aad(aad, file, slot);
        result = crypto_result(vault_decrypt(key, aad, sizeof(aad), slot + S_CIPHER,
            VAULT_KEY_BYTES, slot + S_NONCE, slot + S_TAG, dek));
    }
    vault_crypto_clear(key, sizeof(key));
    if (result == VAULT_OK) {
        result = verify_payload(file, length, dek, payload, &parsed);
        if (result == VAULT_AUTH_FAILED) result = VAULT_INTEGRITY_FAILED;
    }
    if (result == VAULT_OK) *info = parsed;
    else {
        vault_crypto_clear(dek, VAULT_KEY_BYTES);
        vault_crypto_clear(payload, capacity);
    }
    return result;
}

vault_result_t vault_create(vault_random_fn rng, void *context,
    const vault_access_t *device, const vault_access_t *recovery,
    const uint8_t *payload, size_t payload_length, uint8_t *out, size_t capacity, size_t *written)
{
    if (!written) return VAULT_INVALID;
    *written = 0;
    if (!out || !device || !recovery || device->type != VAULT_DEVICE ||
        recovery->type != VAULT_RECOVERY) return VAULT_INVALID;
    vault_result_t result = vault_payload_validate(payload, payload_length);
    if (result != VAULT_OK) return result;
    size_t length = snapshot_length(2, payload_length);
    if (length > capacity || length > VAULT_MAX_FILE) return VAULT_CAPACITY;
    memset(out, 0, length);
    memcpy(out, magic, sizeof(magic));
    write_be(out + H_VERSION, 2, 1);
    write_be(out + H_LENGTH, 2, payload_offset(2));
    write_be(out + H_SEQUENCE, 8, 1);
    write_be(out + H_GENERATION, 8, 1);
    write_be(out + H_COUNT, 2, 2);
    uint8_t dek[VAULT_KEY_BYTES];
    result = crypto_result(vault_random(rng, context, out + H_ID, VAULT_ID_BYTES));
    if (result == VAULT_OK) result = crypto_result(vault_random(rng, context, dek, sizeof(dek)));
    if (result == VAULT_OK) result = wrap_slot(rng, context, out, 0, device, dek);
    if (result == VAULT_OK) result = wrap_slot(rng, context, out, 1, recovery, dek);
    if (result == VAULT_OK) result = encrypt_payload(rng, context, out, 2, dek, payload, payload_length);
    if (result == VAULT_OK) result = seal(out, length, dek, written);
    if (result != VAULT_OK) vault_crypto_clear(out, length);
    vault_crypto_clear(dek, sizeof(dek));
    return result;
}

static vault_result_t set_access(vault_random_fn rng, void *context,
    const uint8_t *file, size_t length, const uint8_t dek[VAULT_KEY_BYTES],
    const vault_access_t *access, uint8_t *out, size_t capacity, size_t *written,
    bool replace_device)
{
    if (!written) return VAULT_INVALID;
    *written = 0;
    if (!out || !dek || !valid_access(access)) return VAULT_INVALID;
    vault_info_t info;
    vault_result_t result = vault_inspect(file, length, &info);
    if (result != VAULT_OK) return result;
    result = authenticate(file, length, dek);
    if (result != VAULT_OK) return result;
    unsigned index = find_slot(file, info.slots, access);
    if (replace_device) {
        // A vault issued by the application contains a device slot and a recovery slot.
        if (info.slots != 2 || access->type != VAULT_DEVICE) return VAULT_INVALID;
        index = slot_at(file, 0)[S_TYPE] == VAULT_DEVICE ? 0 : 1;
        if (slot_at(file, index)[S_TYPE] != VAULT_DEVICE ||
            slot_at(file, 1 - index)[S_TYPE] != VAULT_RECOVERY) return VAULT_INVALID;
    }
    if (index < info.slots && access->type == VAULT_DEVICE &&
        access->iterations < read_be(slot_at(file, index) + S_ITERATIONS, 4)) return VAULT_INVALID;
    unsigned slots = info.slots + (index == info.slots);
    size_t new_length = snapshot_length(slots, info.payload_length);
    if (slots > VAULT_MAX_SLOTS || new_length > capacity || new_length > VAULT_MAX_FILE) return VAULT_CAPACITY;
    if (info.sequence == UINT64_MAX) return VAULT_INVALID;
    memcpy(out, file, payload_offset(info.slots));
    memcpy(out + payload_offset(slots), file + payload_offset(info.slots),
           length - payload_offset(info.slots));
    write_be(out + H_SEQUENCE, 8, info.sequence + 1);
    write_be(out + H_COUNT, 2, slots);
    write_be(out + H_LENGTH, 2, payload_offset(slots));
    result = wrap_slot(rng, context, out, index, access, dek);
    if (result == VAULT_OK) result = seal(out, new_length, dek, written);
    if (result != VAULT_OK) vault_crypto_clear(out, new_length);
    return result;
}

vault_result_t vault_set_access(vault_random_fn rng, void *context,
    const uint8_t *file, size_t length, const uint8_t dek[VAULT_KEY_BYTES],
    const vault_access_t *access, uint8_t *out, size_t capacity, size_t *written)
{
    return set_access(rng, context, file, length, dek, access, out, capacity, written, false);
}

vault_result_t vault_replace_device(vault_random_fn rng, void *context,
    const uint8_t *file, size_t length, const uint8_t dek[VAULT_KEY_BYTES],
    const vault_access_t *access, uint8_t *out, size_t capacity, size_t *written)
{
    return set_access(rng, context, file, length, dek, access, out, capacity, written, true);
}

vault_result_t vault_set_payload(vault_random_fn rng, void *context,
    const uint8_t *file, size_t length, const uint8_t dek[VAULT_KEY_BYTES],
    const uint8_t *payload, size_t payload_length, uint8_t *out, size_t capacity, size_t *written)
{
    if (!written) return VAULT_INVALID;
    *written = 0;
    if (!out || !dek) return VAULT_INVALID;
    vault_info_t info;
    vault_result_t result = vault_inspect(file, length, &info);
    if (result != VAULT_OK) return result;
    result = authenticate(file, length, dek);
    if (result != VAULT_OK) return result;
    result = vault_payload_validate(payload, payload_length);
    if (result != VAULT_OK) return result;
    size_t new_length = snapshot_length(info.slots, payload_length);
    if (new_length > capacity || new_length > VAULT_MAX_FILE) return VAULT_CAPACITY;
    if (info.sequence == UINT64_MAX || info.generation == UINT64_MAX) return VAULT_INVALID;
    memcpy(out, file, payload_offset(info.slots));
    write_be(out + H_SEQUENCE, 8, info.sequence + 1);
    write_be(out + H_GENERATION, 8, info.generation + 1);
    result = encrypt_payload(rng, context, out, info.slots, dek, payload, payload_length);
    if (result == VAULT_OK &&
        !memcmp(out + payload_offset(info.slots) + P_NONCE,
                file + payload_offset(info.slots) + P_NONCE, VAULT_NONCE_BYTES))
        result = VAULT_CRYPTO_ERROR;
    if (result == VAULT_OK) result = seal(out, new_length, dek, written);
    if (result != VAULT_OK) vault_crypto_clear(out, new_length);
    return result;
}
