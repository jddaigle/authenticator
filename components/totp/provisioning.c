#include "totp_internal.h"

#include <string.h>
#include "mbedtls/platform_util.h"

static int base32_value(unsigned char c)
{
    if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= '2' && c <= '7') return c - '2' + 26;
    return -1;
}

totp_result_t totp_base32(totp_text_t input, bool manual, uint8_t *out, size_t *length)
{
    *length = 0;
    if (!input.data || input.length == 0) return TOTP_INVALID_INPUT;
    if (input.length > TOTP_URI_MAX) return TOTP_TOO_LONG;
    unsigned bits = 0;
    uint32_t remaining = 0;
    size_t symbols = 0, padding = 0, used = 0;
    totp_result_t result = TOTP_INVALID_INPUT;
    for (size_t i = 0; i < input.length; i++) {
        unsigned char c = input.data[i];
        if (manual && (c == ' ' || c == '-')) continue;
        if (c == '=') {
            padding++;
            continue;
        }
        int value = base32_value(c);
        if (value < 0 || padding != 0) goto fail;
        symbols++;
        remaining = (remaining << 5) | (unsigned)value;
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            if (used == TOTP_SECRET_MAX) {
                result = TOTP_TOO_LONG;
                goto fail;
            }
            out[used++] = (uint8_t)(remaining >> bits);
            remaining &= (1u << bits) - 1;
        }
    }
    // RFC 4648 valid final quanta: 0, 2, 4, 5 or 7 symbols modulo eight.
    size_t tail = symbols % 8;
    if (used == 0 || remaining != 0 ||
        !(tail == 0 || tail == 2 || tail == 4 || tail == 5 || tail == 7) ||
        (padding != 0 && (tail == 0 || padding != 8 - tail))) goto fail;
    *length = used;
    return TOTP_OK;
fail:
    mbedtls_platform_zeroize(out, TOTP_SECRET_MAX);
    return result;
}

static bool valid_utf8(const char *text, size_t length)
{
    for (size_t i = 0; i < length;) {
        unsigned char c = text[i++];
        uint32_t value;
        unsigned count;
        if (c < 0x80) {
            value = c;
            count = 0;
        } else if (c >= 0xc2 && c <= 0xdf) {
            value = c & 0x1f; count = 1;
        } else if (c >= 0xe0 && c <= 0xef) {
            value = c & 0x0f; count = 2;
        } else if (c >= 0xf0 && c <= 0xf4) {
            value = c & 7; count = 3;
        } else return false;
        if (count > length - i) return false;
        for (unsigned j = 0; j < count; j++) {
            c = text[i++];
            if ((c & 0xc0) != 0x80) return false;
            value = (value << 6) | (c & 0x3f);
        }
        if ((count == 2 && value < 0x800) || (count == 3 && value < 0x10000) ||
            value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff) ||
            value < 0x20 || (value >= 0x7f && value <= 0x9f)) return false;
    }
    return true;
}

totp_result_t totp_validate_field(totp_text_t text, bool required)
{
    if (text.length > TOTP_FIELD_MAX) return TOTP_TOO_LONG;
    if (text.length == 0) return required ? TOTP_INVALID_INPUT : TOTP_OK;
    if (!text.data || !valid_utf8(text.data, text.length) ||
        memchr(text.data, ':', text.length)) return TOTP_INVALID_INPUT;
    bool nonspace = false;
    for (size_t i = 0; i < text.length; i++) {
        if (text.data[i] != ' ') nonspace = true;
    }
    if (!nonspace) return TOTP_INVALID_INPUT;
    return TOTP_OK;
}

static totp_result_t copy_field(totp_text_t text, char *out, bool required)
{
    totp_result_t result = totp_validate_field(text, required);
    if (result == TOTP_OK && text.length) {
        memcpy(out, text.data, text.length);
        out[text.length] = 0;
    }
    return result;
}

totp_result_t totp_parse_manual(totp_text_t issuer, totp_text_t account,
                               totp_text_t secret, totp_algorithm_t algorithm,
                               unsigned digits, unsigned period, totp_account_t *out)
{
    if (!out) return TOTP_INVALID_INPUT;
    totp_account_clear(out);
    if (!totp_parameters_valid(algorithm, digits, period)) return TOTP_UNSUPPORTED;
    totp_result_t result = copy_field(issuer, out->issuer, false);
    if (result == TOTP_OK) result = copy_field(account, out->account, true);
    if (result == TOTP_OK) result = totp_base32(secret, true, out->secret, &out->secret_length);
    if (result != TOTP_OK) {
        totp_account_clear(out);
        return result;
    }
    out->algorithm = algorithm;
    out->digits = digits;
    out->period = period;
    return TOTP_OK;
}

static int hex_value(unsigned char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static totp_result_t decode(totp_text_t encoded, char *out, size_t capacity, size_t *length)
{
    size_t used = 0;
    for (size_t i = 0; i < encoded.length; i++) {
        unsigned char c = encoded.data[i];
        if (c == '%') {
            if (encoded.length - i < 3) return TOTP_INVALID_INPUT;
            int hi = hex_value(encoded.data[i + 1]), lo = hex_value(encoded.data[i + 2]);
            if (hi < 0 || lo < 0) return TOTP_INVALID_INPUT;
            c = (hi << 4) | lo;
            i += 2;
        } else if (c <= 0x20 || c >= 0x7f || c == '#') return TOTP_INVALID_INPUT;
        if (c == 0) return TOTP_INVALID_INPUT;
        if (used >= capacity - 1) return TOTP_TOO_LONG;
        out[used++] = c;
    }
    out[used] = 0;
    *length = used;
    return valid_utf8(out, used) ? TOTP_OK : TOTP_INVALID_INPUT;
}

static bool starts_with(totp_text_t input, const char *prefix)
{
    size_t length = strlen(prefix);
    return input.length >= length && memcmp(input.data, prefix, length) == 0;
}

static bool parse_uint(const char *text, unsigned *out)
{
    unsigned value = 0;
    if (!*text) return false;
    for (; *text; text++) {
        if (*text < '0' || *text > '9' || value > 1000) return false;
        value = value * 10 + (*text - '0');
    }
    *out = value;
    return true;
}

static totp_result_t parse_label(totp_text_t label, totp_account_t *out)
{
    char decoded[2 * TOTP_FIELD_MAX + 3];
    size_t length;
    totp_result_t result = decode(label, decoded, sizeof(decoded), &length);
    if (result != TOTP_OK) return result;
    char *account = decoded;
    char *colon = strchr(decoded, ':');
    if (colon) {
        result = copy_field((totp_text_t){decoded, (size_t)(colon - decoded)}, out->issuer, true);
        if (result != TOTP_OK) return result;
        account = colon + 1;
        while (*account == ' ') account++;
    }
    return copy_field((totp_text_t){account, length - (size_t)(account - decoded)}, out->account, true);
}

enum { PARAM_SECRET=1, PARAM_ISSUER=2, PARAM_ALGORITHM=4, PARAM_DIGITS=8, PARAM_PERIOD=16 };

static totp_result_t parameter(const char *key, char *value, size_t length,
                               unsigned *seen, totp_account_t *out)
{
    unsigned bit;
    if (!strcmp(key, "secret")) bit = PARAM_SECRET;
    else if (!strcmp(key, "issuer")) bit = PARAM_ISSUER;
    else if (!strcmp(key, "algorithm")) bit = PARAM_ALGORITHM;
    else if (!strcmp(key, "digits")) bit = PARAM_DIGITS;
    else if (!strcmp(key, "period")) bit = PARAM_PERIOD;
    else return TOTP_UNSUPPORTED;
    if (*seen & bit) return TOTP_INVALID_INPUT;
    *seen |= bit;

    switch (bit) {
    case PARAM_SECRET:
        return totp_base32((totp_text_t){value, length}, false, out->secret, &out->secret_length);
    case PARAM_ISSUER:
        if (*out->issuer && strcmp(out->issuer, value)) return TOTP_ISSUER_MISMATCH;
        return copy_field((totp_text_t){value, length}, out->issuer, true);
    case PARAM_ALGORITHM:
        if (!strcmp(value, "SHA1")) out->algorithm = TOTP_SHA1;
        else if (!strcmp(value, "SHA256")) out->algorithm = TOTP_SHA256;
        else if (!strcmp(value, "SHA512")) out->algorithm = TOTP_SHA512;
        else return TOTP_UNSUPPORTED;
        break;
    case PARAM_DIGITS:
        if (!parse_uint(value, &out->digits)) return TOTP_INVALID_INPUT;
        break;
    case PARAM_PERIOD:
        if (!parse_uint(value, &out->period)) return TOTP_INVALID_INPUT;
        break;
    }
    return TOTP_OK;
}

static totp_result_t parse_query(totp_text_t query, totp_account_t *out)
{
    unsigned seen = 0;
    while (query.length) {
        const char *amp = memchr(query.data, '&', query.length);
        size_t size = amp ? (size_t)(amp - query.data) : query.length;
        const char *eq = memchr(query.data, '=', size);
        if (!eq || eq == query.data) return TOTP_INVALID_INPUT;
        size_t key_size = eq - query.data, length;
        char key[16];
        char value[TOTP_SECRET_MAX * 8 / 5 + 10];
        totp_result_t r = decode((totp_text_t){query.data, key_size}, key, sizeof(key), &length);
        if (r == TOTP_OK) {
            r = decode((totp_text_t){eq + 1, size - key_size - 1}, value, sizeof(value), &length);
        }
        if (r == TOTP_OK) r = parameter(key, value, length, &seen, out);
        mbedtls_platform_zeroize(value, sizeof(value));
        if (r != TOTP_OK) return r;
        if (!amp) break;
        query.data += size + 1;
        query.length -= size + 1;
        if (!query.length) return TOTP_INVALID_INPUT;
    }
    if (!(seen & PARAM_SECRET)) return TOTP_INVALID_INPUT;
    return totp_parameters_valid(out->algorithm, out->digits, out->period) ? TOTP_OK : TOTP_UNSUPPORTED;
}

totp_result_t totp_parse_uri(totp_text_t uri, totp_account_t *out)
{
    if (!out) return TOTP_INVALID_INPUT;
    totp_account_clear(out);
    if (!uri.data || uri.length == 0) return TOTP_INVALID_INPUT;
    if (uri.length > TOTP_URI_MAX) return TOTP_TOO_LONG;
    const char *prefix = "otpauth://totp/";
    if (!starts_with(uri, prefix)) {
        return starts_with(uri, "otpauth://hotp/") || starts_with(uri, "otpauth-migration:") ?
               TOTP_UNSUPPORTED : TOTP_INVALID_INPUT;
    }
    uri.data += strlen(prefix);
    uri.length -= strlen(prefix);
    const char *query = memchr(uri.data, '?', uri.length);
    if (!query || query == uri.data || memchr(uri.data, '/', query - uri.data) ||
        memchr(uri.data, '#', uri.length)) return TOTP_INVALID_INPUT;
    out->algorithm = TOTP_SHA1;
    out->digits = 6;
    out->period = 30;
    size_t label_length = query - uri.data;
    totp_result_t result = parse_label((totp_text_t){uri.data, label_length}, out);
    if (result == TOTP_OK) {
        result = parse_query((totp_text_t){query + 1, uri.length - label_length - 1}, out);
    }
    if (result != TOTP_OK) totp_account_clear(out);
    return result;
}
