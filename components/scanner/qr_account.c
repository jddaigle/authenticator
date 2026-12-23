#include "quirc.h"
#include "qr_account.h"
#include "vault_crypto.h"
#include <string.h>

typedef enum { IMAGE_FULL, IMAGE_CENTER, IMAGE_INVERTED } image_mode_t;

static void prepare_image(uint8_t *image, const uint8_t *gray, int width, int height, image_mode_t mode)
{
    size_t length = (size_t)width * (size_t)height;
    if (mode == IMAGE_FULL) {
        memcpy(image, gray, length);
    } else if (mode == IMAGE_INVERTED) {
        for (size_t i = 0; i < length; i++) image[i] = (uint8_t)(255 - gray[i]);
    } else {
        // Retry using the central 75% of the frame. This reduces distraction
        // from high-contrast backgrounds and enlarges small module patterns
        // for the decoder, without allocating another image.
        int cropped_width = width * 3 / 4;
        int cropped_height = height * 3 / 4;
        int left = (width - cropped_width) / 2, top = (height - cropped_height) / 2;
        for (int y = 0; y < height; y++) {
            const uint8_t *row = gray + (size_t)(top + y * cropped_height / height) * width;
            for (int x = 0; x < width; x++)
                image[(size_t)y * width + x] = row[left + x * cropped_width / width];
        }
    }
}

static qr_account_result_t decode_pass(struct quirc *decoder, struct quirc_code *code,
    struct quirc_data *data, const uint8_t *gray, size_t length, void *out, size_t out_size,
    qr_payload_parser_t parse, image_mode_t mode)
{
    int width, height;
    uint8_t *image = quirc_begin(decoder, &width, &height);
    if (!image || width <= 0 || height <= 0 || (size_t)width * (size_t)height != length)
        return QR_ACCOUNT_UNREADABLE;

    prepare_image(image, gray, width, height, mode);
    quirc_end(decoder);
    int count = quirc_count(decoder);
    qr_account_result_t result = count ? QR_ACCOUNT_UNREADABLE : QR_ACCOUNT_NONE;
    // A single QR can produce several candidate grids. Decode a bounded
    // number and reject distinct valid payloads, not false grids.
    enum { MAX_GRIDS = 16 };
    if (count > MAX_GRIDS) result = QR_ACCOUNT_MULTIPLE;
    else for (int i = 0; i < count; i++) {
        quirc_extract(decoder, i, code);
        quirc_decode_error_t error = quirc_decode(code, data);
        if (error != QUIRC_SUCCESS) {
            quirc_flip(code);
            error = quirc_decode(code, data);
        }
        if (error != QUIRC_SUCCESS) continue;
        if (result != QR_ACCOUNT_VALID) result = QR_ACCOUNT_INVALID;

        uint8_t candidate[sizeof(totp_account_t)] = {0};
        bool valid = data->payload_len > 0 &&
            parse((const char *)data->payload, (size_t)data->payload_len, candidate);
        bool ambiguous = valid && result == QR_ACCOUNT_VALID && memcmp(out, candidate, out_size);
        if (valid) memcpy(out, candidate, out_size);
        vault_crypto_clear(candidate, sizeof(candidate));
        if (ambiguous) {
            result = QR_ACCOUNT_MULTIPLE;
            vault_crypto_clear(out, out_size);
            break;
        }
        if (valid) result = QR_ACCOUNT_VALID;
    }
    // The pinned quirc build aliases its byte-per-pixel region image.
    vault_crypto_clear(image, length);
    vault_crypto_clear(code, sizeof(*code));
    vault_crypto_clear(data, sizeof(*data));
    return result;
}

bool qr_account_parse(const char *text, size_t length, void *out)
{
    totp_account_t account = {0};
    bool valid = length <= TOTP_URI_MAX &&
        totp_parse_uri((totp_text_t){text, length}, &account) == TOTP_OK;
    if (valid) memcpy(out, &account, sizeof(account));
    totp_account_clear(&account);
    return valid;
}

qr_account_result_t qr_payload_decode(struct quirc *decoder, struct quirc_code *code,
    struct quirc_data *data, const uint8_t *gray, size_t length, void *out,
    size_t out_size, qr_payload_parser_t parse)
{
    if (!out || !out_size || out_size > sizeof(totp_account_t)) return QR_ACCOUNT_UNREADABLE;
    vault_crypto_clear(out, out_size);
    if (!decoder || !code || !data || !gray || !parse) return QR_ACCOUNT_UNREADABLE;
    qr_account_result_t result = decode_pass(decoder, code, data, gray, length, out, out_size, parse, IMAGE_FULL);
    if (result == QR_ACCOUNT_NONE || result == QR_ACCOUNT_UNREADABLE) {
        qr_account_result_t retry = decode_pass(decoder, code, data, gray, length, out, out_size, parse, IMAGE_CENTER);
        if (retry != QR_ACCOUNT_NONE) result = retry;
    }
    if (result == QR_ACCOUNT_NONE || result == QR_ACCOUNT_UNREADABLE) {
        qr_account_result_t retry = decode_pass(decoder, code, data, gray, length, out, out_size, parse, IMAGE_INVERTED);
        if (retry != QR_ACCOUNT_NONE) result = retry;
    }
    return result;
}

qr_account_result_t qr_account_decode(struct quirc *decoder, struct quirc_code *code,
    struct quirc_data *data, const uint8_t *gray, size_t length, totp_account_t *out)
{
    return qr_payload_decode(decoder, code, data, gray, length, out, sizeof(*out), qr_account_parse);
}
