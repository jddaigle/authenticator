#include "collection.h"

#include <string.h>

static const char prefix[] = "totpvault-recovery:v1:";

void collection_encode_recovery(const uint8_t key[VAULT_KEY_BYTES], const uint8_t id[VAULT_ID_BYTES],
    char grouped[COLLECTION_GROUPED_CHARS + 1], char uri[COLLECTION_RECOVERY_URI_MAX])
{
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
    static const char hex[] = "0123456789abcdef";
    char raw[COLLECTION_RECOVERY_CHARS + 1];
    size_t count = 0;
    unsigned bits = 0;
    uint32_t accumulator = 0;
    for (size_t i = 0; i < VAULT_KEY_BYTES; i++) {
        accumulator = (accumulator << 8) | key[i];
        bits += 8;
        while (bits >= 5) {
            bits -= 5;
            raw[count++] = alphabet[(accumulator >> bits) & 31];
        }
    }
    if (bits) raw[count++] = alphabet[(accumulator << (5 - bits)) & 31];
    raw[count] = 0;
    size_t offset = 0;
    for (size_t i = 0; i < count; i++) {
        if (i && i % 4 == 0) grouped[offset++] = ' ';
        grouped[offset++] = raw[i];
    }
    grouped[offset] = 0;
    memcpy(uri, prefix, sizeof(prefix) - 1);
    offset = sizeof(prefix) - 1;
    for (size_t i = 0; i < VAULT_ID_BYTES; i++) {
        uri[offset++] = hex[id[i] >> 4];
        uri[offset++] = hex[id[i] & 15];
    }
    uri[offset++] = ':';
    memcpy(uri + offset, raw, count + 1);
    vault_crypto_clear(raw, sizeof(raw));
}

bool collection_decode_recovery(const char *text, uint8_t key[VAULT_KEY_BYTES])
{
    size_t count = 0, written = 0;
    unsigned bits = 0;
    uint32_t accumulator = 0;
    for (; *text; text++) {
        if (*text == ' ') continue;
        if (++count > COLLECTION_RECOVERY_CHARS) break;
        unsigned value;
        if (*text >= 'A' && *text <= 'Z') value = *text - 'A';
        else if (*text >= '2' && *text <= '7') value = *text - '2' + 26;
        else break;
        accumulator = (accumulator << 5) | value;
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            key[written++] = (uint8_t)(accumulator >> bits);
        }
    }
    if (!*text && written == VAULT_KEY_BYTES && (accumulator & 15) == 0) return true;
    vault_crypto_clear(key, VAULT_KEY_BYTES);
    return false;
}

bool collection_parse_recovery_qr(const char *text, size_t length, void *out)
{
    const size_t id_offset = sizeof(prefix) - 1;
    const size_t separator = id_offset + 2 * VAULT_ID_BYTES;
    if (length != separator + 1 + COLLECTION_RECOVERY_CHARS ||
        memcmp(text, prefix, id_offset) || text[separator] != ':') return false;

    collection_recovery_credential_t credential = {.has_id = true};
    for (size_t i = 0; i < 2 * VAULT_ID_BYTES; i++) {
        char digit = text[id_offset + i];
        unsigned value;
        if (digit >= '0' && digit <= '9') value = digit - '0';
        else if (digit >= 'a' && digit <= 'f') value = digit - 'a' + 10;
        else return false;
        credential.id[i / 2] = (uint8_t)((credential.id[i / 2] << 4) | value);
    }

    char key[COLLECTION_RECOVERY_CHARS + 1] = {0};
    memcpy(key, text + separator + 1, COLLECTION_RECOVERY_CHARS);
    bool valid = !memchr(key, 0, COLLECTION_RECOVERY_CHARS) &&
        collection_decode_recovery(key, credential.key);
    if (valid) memcpy(out, &credential, sizeof(credential));
    vault_crypto_clear(key, sizeof(key));
    vault_crypto_clear(&credential, sizeof(credential));
    return valid;
}
