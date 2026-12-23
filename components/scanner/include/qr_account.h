#pragma once
#include "totp.h"
struct quirc;
struct quirc_code;
struct quirc_data;

typedef enum {
    QR_ACCOUNT_NONE,
    QR_ACCOUNT_VALID,
    QR_ACCOUNT_UNREADABLE,
    QR_ACCOUNT_INVALID,
    QR_ACCOUNT_MULTIPLE,
} qr_account_result_t;

// Decode a single QR from a grayscale image. The caller owns the pre-sized
// decoder and heap-backed work areas. No raw QR payload leaves this function.
qr_account_result_t qr_account_decode(struct quirc *decoder, struct quirc_code *code,
    struct quirc_data *data, const uint8_t *gray, size_t length, totp_account_t *out);

// Parsers write a fully initialized result using memcpy. Decoded results are
// compared byte for byte to reject ambiguous captures.
typedef bool (*qr_payload_parser_t)(const char *text, size_t length, void *out);
bool qr_account_parse(const char *text, size_t length, void *out);
qr_account_result_t qr_payload_decode(struct quirc *decoder, struct quirc_code *code,
    struct quirc_data *data, const uint8_t *gray, size_t length, void *out,
    size_t out_size, qr_payload_parser_t parse);
