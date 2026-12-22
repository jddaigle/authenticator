#include "collection.h"

#include <string.h>

void collection_encode_recovery(const uint8_t key[VAULT_KEY_BYTES], const uint8_t id[VAULT_ID_BYTES],
    char grouped[COLLECTION_GROUPED_CHARS + 1], char uri[COLLECTION_RECOVERY_URI_MAX])
{
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
    static const char hex[] = "0123456789abcdef";
    static const char prefix[] = "totpvault-recovery:v1:";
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
