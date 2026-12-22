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
    struct quirc_data *data, const uint8_t *gray, size_t length, totp_account_t *out,
    image_mode_t mode)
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
    // number and reject distinct valid account payloads, not false grids.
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

        totp_account_t candidate;
        if (data->payload_len > 0 && data->payload_len <= TOTP_URI_MAX &&
            totp_parse_uri((totp_text_t){(const char *)data->payload, (size_t)data->payload_len}, &candidate) == TOTP_OK) {
            if (result == QR_ACCOUNT_VALID && memcmp(out, &candidate, sizeof(candidate))) {
                result = QR_ACCOUNT_MULTIPLE;
                totp_account_clear(out);
                totp_account_clear(&candidate);
                break;
            }
            *out = candidate;
            result = QR_ACCOUNT_VALID;
        }
        totp_account_clear(&candidate);
    }
    // The pinned quirc build aliases its byte-per-pixel region image.
    vault_crypto_clear(image, length);
    vault_crypto_clear(code, sizeof(*code));
    vault_crypto_clear(data, sizeof(*data));
    return result;
}

qr_account_result_t qr_account_decode(struct quirc *decoder, struct quirc_code *code,
    struct quirc_data *data, const uint8_t *gray, size_t length, totp_account_t *out)
{
    totp_account_clear(out);
    if (!decoder || !code || !data || !gray || !out) return QR_ACCOUNT_UNREADABLE;
    qr_account_result_t result = decode_pass(decoder, code, data, gray, length, out, IMAGE_FULL);
    if (result == QR_ACCOUNT_NONE || result == QR_ACCOUNT_UNREADABLE) {
        qr_account_result_t retry = decode_pass(decoder, code, data, gray, length, out, IMAGE_CENTER);
        if (retry != QR_ACCOUNT_NONE) result = retry;
    }
    if (result == QR_ACCOUNT_NONE || result == QR_ACCOUNT_UNREADABLE) {
        qr_account_result_t retry = decode_pass(decoder, code, data, gray, length, out, IMAGE_INVERTED);
        if (retry != QR_ACCOUNT_NONE) result = retry;
    }
    return result;
}
