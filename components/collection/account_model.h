#pragma once
#include "vault.h"

typedef struct {
    size_t count;
    uint64_t generation;
    uint8_t manifest[VAULT_MANIFEST_BYTES];
    char name[TOTP_FIELD_MAX + 1];
    vault_account_t items[];
} collection_records_t;

typedef enum {
    ACCOUNT_CHANGE_OK,
    ACCOUNT_CHANGE_INVALID,
    ACCOUNT_CHANGE_DUPLICATE,
    ACCOUNT_CHANGE_CAPACITY,
} account_change_result_t;

size_t collection_records_size(size_t count);
collection_records_t *collection_records_decode(const uint8_t *payload, size_t length,
    const vault_info_t *info, const uint8_t manifest[VAULT_MANIFEST_BYTES]);
void collection_records_free(collection_records_t *records);
size_t collection_account_duplicate_index(const collection_records_t *records, size_t index, const totp_account_t *account);
account_change_result_t collection_account_parse(const collection_records_t *records,
    size_t index, totp_text_t issuer, totp_text_t account, totp_text_t secret,
    bool replace_secret, totp_algorithm_t algorithm, unsigned digits, unsigned period,
    totp_account_t *out);
account_change_result_t collection_records_change(const collection_records_t *records,
    size_t index, const totp_account_t *draft, const uint8_t *new_id,
    bool remove, collection_records_t **out);
