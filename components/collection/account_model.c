#include "account_model.h"
#include <stdlib.h>
#include <string.h>

size_t collection_records_size(size_t count)
{
    return count <= VAULT_MAX_ACCOUNTS ? sizeof(collection_records_t) + count * sizeof(vault_account_t) : 0;
}

collection_records_t *collection_records_decode(const uint8_t *payload, size_t length,
    const vault_info_t *info, const uint8_t manifest[VAULT_MANIFEST_BYTES])
{
    size_t count;
    if (!info || !manifest || vault_payload_summary(payload, length, &count) != VAULT_OK) return NULL;
    collection_records_t *records = calloc(1, collection_records_size(count));
    if (!records) return NULL;
    records->count = count;
    if (vault_payload_decode(payload, length, records->name, records->items, count, &count) != VAULT_OK) {
        collection_records_free(records);
        return NULL;
    }
    records->generation = info->generation;
    memcpy(records->manifest, manifest, sizeof(records->manifest));
    return records;
}

void collection_records_free(collection_records_t *records)
{
    if (records) {
        vault_crypto_clear(records, collection_records_size(records->count));
        free(records);
    }
}

size_t collection_account_duplicate_index(const collection_records_t *records, size_t index, const totp_account_t *account)
{
    for (size_t i = 0; i < records->count; i++) {
        if (i != index && totp_same_identity(&records->items[i].account, account)) return i;
    }
    return SIZE_MAX;
}

account_change_result_t collection_account_parse(const collection_records_t *records,
    size_t index, totp_text_t issuer, totp_text_t account, totp_text_t secret,
    bool replace_secret, totp_algorithm_t algorithm, unsigned digits, unsigned period,
    totp_account_t *out)
{
    if (!out) return ACCOUNT_CHANGE_INVALID;
    totp_account_clear(out);
    if (!records || (index != SIZE_MAX && index >= records->count)) return ACCOUNT_CHANGE_INVALID;
    if (index == SIZE_MAX && records->count >= VAULT_MAX_ACCOUNTS) return ACCOUNT_CHANGE_CAPACITY;
    if (index == SIZE_MAX || replace_secret) {
        if (totp_parse_manual(issuer, account, secret, algorithm, digits, period, out) != TOTP_OK)
            return ACCOUNT_CHANGE_INVALID;
    } else {
        if (secret.length || !totp_parameters_valid(algorithm, digits, period) ||
            totp_validate_field(issuer, false) != TOTP_OK ||
            totp_validate_field(account, true) != TOTP_OK) return ACCOUNT_CHANGE_INVALID;
        const totp_account_t *old = &records->items[index].account;
        if (issuer.length) memcpy(out->issuer, issuer.data, issuer.length);
        memcpy(out->account, account.data, account.length);
        memcpy(out->secret, old->secret, old->secret_length);
        out->secret_length = old->secret_length;
        out->algorithm = algorithm;
        out->digits = digits;
        out->period = period;
    }
    if (collection_account_duplicate_index(records, index, out) != SIZE_MAX) {
        totp_account_clear(out);
        return ACCOUNT_CHANGE_DUPLICATE;
    }
    return ACCOUNT_CHANGE_OK;
}

account_change_result_t collection_records_change(const collection_records_t *records,
    size_t index, const totp_account_t *draft, const uint8_t *new_id,
    bool remove, collection_records_t **out)
{
    if (!out) return ACCOUNT_CHANGE_INVALID;
    *out = NULL;
    if (!records || (index != SIZE_MAX && index >= records->count) ||
        (remove && index == SIZE_MAX) || (!remove && !draft) ||
        (index == SIZE_MAX && !new_id)) return ACCOUNT_CHANGE_INVALID;
    if (index == SIZE_MAX && records->count >= VAULT_MAX_ACCOUNTS) return ACCOUNT_CHANGE_CAPACITY;
    if (!remove && collection_account_duplicate_index(records, index, draft) != SIZE_MAX) return ACCOUNT_CHANGE_DUPLICATE;
    if (index == SIZE_MAX) {
        for (size_t i = 0; i < records->count; i++)
            if (!memcmp(new_id, records->items[i].id, VAULT_ID_BYTES)) return ACCOUNT_CHANGE_INVALID;
    }
    size_t count = records->count;
    if (remove) count--;
    else if (index == SIZE_MAX) count++;
    collection_records_t *next = calloc(1, collection_records_size(count));
    if (!next) return ACCOUNT_CHANGE_CAPACITY;
    next->count = count;
    next->generation = records->generation;
    memcpy(next->manifest, records->manifest, sizeof(next->manifest));
    memcpy(next->name, records->name, sizeof(next->name));
    if (remove) {
        memcpy(next->items, records->items, index * sizeof(vault_account_t));
        memcpy(next->items + index, records->items + index + 1,
               (records->count - index - 1) * sizeof(vault_account_t));
    } else {
        memcpy(next->items, records->items, records->count * sizeof(vault_account_t));
        if (index == SIZE_MAX) {
            index = records->count;
            memcpy(next->items[index].id, new_id, VAULT_ID_BYTES);
        }
        next->items[index].account = *draft;
    }
    *out = next;
    return ACCOUNT_CHANGE_OK;
}
