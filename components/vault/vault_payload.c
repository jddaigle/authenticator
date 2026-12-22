#include "vault.h"
#include "vault_bytes.h"

#include <string.h>

enum { PAYLOAD_HEADER = 4, ACCOUNT_HEADER = 22 };

static size_t field_length(const char *field)
{
    size_t length = 0;
    while (length <= TOTP_FIELD_MAX && field[length]) length++;
    return length;
}

static bool valid_fields(const uint8_t *issuer, size_t issuer_len,
                         const uint8_t *account, size_t account_len)
{
    return totp_validate_field((totp_text_t){(const char *)issuer, issuer_len}, false) == TOTP_OK &&
           totp_validate_field((totp_text_t){(const char *)account, account_len}, true) == TOTP_OK;
}

static vault_result_t parse(const uint8_t *data, size_t length, char *name,
                            vault_account_t *accounts, size_t capacity, size_t *count)
{
    if (!data || length < PAYLOAD_HEADER || length > VAULT_MAX_FILE) return VAULT_INVALID;
    if (data[0] != 1) return VAULT_UNSUPPORTED;
    size_t name_len = data[1];
    size_t total = read_be(data + 2, 2);
    if (total > VAULT_MAX_ACCOUNTS || name_len > length - PAYLOAD_HEADER ||
        totp_validate_field((totp_text_t){(const char *)data + PAYLOAD_HEADER, name_len}, true) != TOTP_OK)
        return VAULT_INVALID;
    if (accounts && total > capacity) return VAULT_CAPACITY;

    size_t offset = PAYLOAD_HEADER + name_len;
    uint32_t offsets[VAULT_MAX_ACCOUNTS];
    for (size_t i = 0; i < total; i++) {
        if (length - offset < ACCOUNT_HEADER) return VAULT_INVALID;
        const uint8_t *record = data + offset;
        size_t issuer_len = record[19], account_len = record[20], secret_len = record[21];
        size_t record_len = ACCOUNT_HEADER + issuer_len + account_len + secret_len;
        if (record_len > length - offset || !secret_len || secret_len > TOTP_SECRET_MAX ||
            !totp_parameters_valid((totp_algorithm_t)record[16], record[17], record[18]) ||
            !valid_fields(record + ACCOUNT_HEADER, issuer_len,
                          record + ACCOUNT_HEADER + issuer_len, account_len)) return VAULT_INVALID;
        for (size_t j = 0; j < i; j++) {
            if (memcmp(record, data + offsets[j], VAULT_ID_BYTES) == 0) return VAULT_INVALID;
        }
        offsets[i] = (uint32_t)offset;
        offset += record_len;
    }
    if (offset != length) return VAULT_INVALID;
    if (name) {
        memcpy(name, data + PAYLOAD_HEADER, name_len);
        name[name_len] = 0;
    }
    if (accounts) {
        for (size_t i = 0; i < total; i++) {
            const uint8_t *record = data + offsets[i];
            vault_account_t *entry = &accounts[i];
            memcpy(entry->id, record, VAULT_ID_BYTES);
            entry->account.algorithm = (totp_algorithm_t)record[16];
            entry->account.digits = record[17];
            entry->account.period = record[18];
            size_t issuer_len = record[19], account_len = record[20];
            entry->account.secret_length = record[21];
            memcpy(entry->account.issuer, record + ACCOUNT_HEADER, issuer_len);
            memcpy(entry->account.account, record + ACCOUNT_HEADER + issuer_len, account_len);
            memcpy(entry->account.secret, record + ACCOUNT_HEADER + issuer_len + account_len, record[21]);
        }
    }
    if (count) *count = total;
    return VAULT_OK;
}

vault_result_t vault_payload_summary(const uint8_t *data, size_t length, size_t *count)
{
    if (!count) return VAULT_INVALID;
    *count = 0;
    return parse(data, length, NULL, NULL, 0, count);
}

vault_result_t vault_payload_validate(const uint8_t *data, size_t length)
{
    return parse(data, length, NULL, NULL, 0, NULL);
}

vault_result_t vault_payload_decode(const uint8_t *data, size_t length,
    char name[TOTP_FIELD_MAX + 1], vault_account_t *accounts, size_t capacity, size_t *count)
{
    if (!name || !count || capacity > VAULT_MAX_ACCOUNTS || (!accounts && capacity)) return VAULT_INVALID;
    vault_crypto_clear(name, TOTP_FIELD_MAX + 1);
    vault_crypto_clear(accounts, capacity * sizeof(*accounts));
    *count = 0;
    if (!accounts && length >= PAYLOAD_HEADER && data && read_be(data + 2, 2)) return VAULT_CAPACITY;
    return parse(data, length, name, accounts, capacity, count);
}

vault_result_t vault_payload_encode(const char *name, const vault_account_t *accounts,
    size_t count, uint8_t *out, size_t capacity, size_t *length)
{
    if (!length) return VAULT_INVALID;
    *length = 0;
    if (!name || !out || count > VAULT_MAX_ACCOUNTS || (!accounts && count)) return VAULT_INVALID;
    size_t name_len = field_length(name);
    if (totp_validate_field((totp_text_t){name, name_len}, true) != TOTP_OK) return VAULT_INVALID;
    if (capacity < PAYLOAD_HEADER + name_len) return VAULT_CAPACITY;
    out[0] = 1;
    out[1] = (uint8_t)name_len;
    write_be(out + 2, 2, count);
    memcpy(out + PAYLOAD_HEADER, name, name_len);
    size_t offset = PAYLOAD_HEADER + name_len;
    vault_result_t result = VAULT_INVALID;
    for (size_t i = 0; i < count; i++) {
        const totp_account_t *account = &accounts[i].account;
        size_t issuer_len = field_length(account->issuer), account_len = field_length(account->account);
        size_t secret_len = account->secret_length;
        if (!secret_len || secret_len > TOTP_SECRET_MAX ||
            !totp_parameters_valid(account->algorithm, account->digits, account->period) ||
            !valid_fields((const uint8_t *)account->issuer, issuer_len,
                          (const uint8_t *)account->account, account_len)) goto failed;
        size_t record_len = ACCOUNT_HEADER + issuer_len + account_len + secret_len;
        if (record_len > capacity - offset) {
            result = VAULT_CAPACITY;
            goto failed;
        }
        uint8_t *record = out + offset;
        memcpy(record, accounts[i].id, VAULT_ID_BYTES);
        record[16] = (uint8_t)account->algorithm;
        record[17] = (uint8_t)account->digits;
        record[18] = (uint8_t)account->period;
        record[19] = (uint8_t)issuer_len;
        record[20] = (uint8_t)account_len;
        record[21] = (uint8_t)secret_len;
        memcpy(record + ACCOUNT_HEADER, account->issuer, issuer_len);
        memcpy(record + ACCOUNT_HEADER + issuer_len, account->account, account_len);
        memcpy(record + ACCOUNT_HEADER + issuer_len + account_len, account->secret, secret_len);
        offset += record_len;
    }
    result = vault_payload_validate(out, offset);
    if (result == VAULT_OK) {
        *length = offset;
        return result;
    }
failed:
    vault_crypto_clear(out, offset);
    return result;
}
