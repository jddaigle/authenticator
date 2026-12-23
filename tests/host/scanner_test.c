#include "quirc.h"
#include "qr_account.h"
#include "collection.h"
#include "scanner_image.h"
#include "qrcodegen.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void render(uint8_t *image, int width, int height, const char *uri,
                   int center_x, int center_y, int scale, bool mirror)
{
    uint8_t code[qrcodegen_BUFFER_LEN_MAX], temporary[qrcodegen_BUFFER_LEN_MAX];
    assert(qrcodegen_encodeText(uri, temporary, code, qrcodegen_Ecc_MEDIUM, 1, 40,
                                qrcodegen_Mask_AUTO, true));
    int size = qrcodegen_getSize(code);
    int left = center_x - size * scale / 2, top = center_y - size * scale / 2;
    assert(left >= 4 * scale && top >= 4 * scale &&
           left + (size + 4) * scale <= width && top + (size + 4) * scale <= height);
    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            if (!qrcodegen_getModule(code, mirror ? size - 1 - x : x, y)) continue;
            for (int dy = 0; dy < scale; dy++)
                memset(image + (top + y * scale + dy) * width + left + x * scale, 0, (size_t)scale);
        }
    }
}

static void check_valid(struct quirc *decoder, struct quirc_code *code, struct quirc_data *data,
                        uint8_t *image, int width, int height, bool mirror)
{
    const char *uri = "otpauth://totp/Lab:user?secret=JBSWY3DPEHPK3PXP&issuer=Lab&algorithm=SHA256&digits=8&period=60";
    size_t length = (size_t)width * (size_t)height;
    memset(image, 255, length);
    render(image, width, height, uri, width / 2, height / 2, height == 240 ? 4 : 8, mirror);
    totp_account_t account;
    qr_account_result_t result = qr_account_decode(decoder, code, data, image, length, &account);
    if (result != QR_ACCOUNT_VALID) fprintf(stderr, "QR fixture %dx%d mirror=%d result=%d\n", width, height, mirror, result);
    assert(result == QR_ACCOUNT_VALID);
    assert(!strcmp(account.issuer, "Lab") && !strcmp(account.account, "user"));
    assert(account.algorithm == TOTP_SHA256 && account.digits == 8 && account.period == 60);
    assert(account.secret_length == 10);
    int w, h;
    uint8_t *decoded_image = quirc_begin(decoder, &w, &h);
    for (size_t i = 0; i < length; i++) assert(!decoded_image[i]);
    for (size_t i = 0; i < sizeof(*data); i++) assert(!((uint8_t *)data)[i]);
    totp_account_clear(&account);
}

int main(int argc, char **argv)
{
    struct quirc *decoder = quirc_new();
    struct quirc_code *code = malloc(sizeof(*code));
    struct quirc_data *data = malloc(sizeof(*data));
    uint8_t *image = malloc(640 * 480);
    assert(decoder && code && data && image);
    for (int width = 320; width <= 640; width *= 2) {
        int height = width * 3 / 4;
        size_t length = (size_t)width * (size_t)height;
        assert(quirc_resize(decoder, width, height) == 0);
        check_valid(decoder, code, data, image, width, height, false);
        check_valid(decoder, code, data, image, width, height, true);
        memset(image, 255, length);
        render(image, width, height, "otpauth://totp/Example:camera-demo?secret=JBSWY3DPEHPK3PXP",
               width / 2, height / 2, height == 240 ? 4 : 8, false);
        for (size_t i = 0; i < length; i++) image[i] = (uint8_t)(255 - image[i]);
        totp_account_t inverted;
        assert(qr_account_decode(decoder, code, data, image, length, &inverted) == QR_ACCOUNT_VALID);
        assert(!strcmp(inverted.account, "camera-demo"));
        totp_account_clear(&inverted);

        totp_account_t account;
        memset(image, 255, length);
        assert(qr_account_decode(decoder, code, data, image, length, &account) == QR_ACCOUNT_NONE);
        memset(image, 255, length);
        render(image, width, height, "https://example.invalid/", width / 2, height / 2, 4, false);
        assert(qr_account_decode(decoder, code, data, image, length, &account) == QR_ACCOUNT_INVALID);
        assert(!account.secret_length && !account.account[0]);
        uint8_t key[VAULT_KEY_BYTES] = {1, 2, 3};
        uint8_t vault_id[VAULT_ID_BYTES] = {4, 5, 6};
        char text[COLLECTION_GROUPED_CHARS + 1], uri[COLLECTION_RECOVERY_URI_MAX];
        collection_encode_recovery(key, vault_id, text, uri);
        memset(image, 255, length);
        render(image, width, height, uri, width / 2, height / 2, 3, false);
        assert(qr_account_decode(decoder, code, data, image, length, &account) == QR_ACCOUNT_INVALID);
        collection_recovery_credential_t recovery;
        assert(qr_payload_decode(decoder, code, data, image, length, &recovery, sizeof(recovery),
                                 collection_parse_recovery_qr) == QR_ACCOUNT_VALID);
        assert(recovery.has_id && !memcmp(recovery.id, vault_id, sizeof(vault_id)) &&
               !memcmp(recovery.key, key, sizeof(key)));
        memset(image, 255, length);
        render(image, width, height, "otpauth://totp/Test?secret=JBSWY3DP", width / 2, height / 2, 4, false);
        assert(qr_payload_decode(decoder, code, data, image, length, &recovery, sizeof(recovery),
                                 collection_parse_recovery_qr) == QR_ACCOUNT_INVALID);
        assert(!recovery.has_id);
        memset(image, 255, length);
        render(image, width, height, "otpauth://totp/Test?secret=BAD!", width / 2, height / 2, 4, false);
        assert(qr_account_decode(decoder, code, data, image, length, &account) == QR_ACCOUNT_INVALID);
        memset(image, 255, length);
        render(image, width, height, "otpauth://totp/One?secret=JBSWY3DP", width / 4, height / 2, 3, false);
        render(image, width, height, "otpauth://totp/Two?secret=JBSWY3DP", width * 3 / 4, height / 2, 3, false);
        assert(qr_account_decode(decoder, code, data, image, length, &account) == QR_ACCOUNT_MULTIPLE);
        assert(!account.secret_length);
    }
    uint8_t *rotated = malloc(SCANNER_PREVIEW_BYTES);
    assert(rotated);
    for (unsigned width = 320; width <= 640; width *= 2) {
        unsigned height = width * 3 / 4;
        unsigned crop_x = (width - SCANNER_PREVIEW_HEIGHT) / 2;
        for (unsigned y = 0; y < height; y++) {
            for (unsigned x = 0; x < width; x++)
                image[y * width + x] = (uint8_t)(x * 31 + y * 17);
        }
        scanner_image_rotate_ccw(image, width, height, rotated);
        for (unsigned y = 0; y < SCANNER_PREVIEW_HEIGHT; y++) {
            for (unsigned x = 0; x < height; x++)
                assert(rotated[y * height + x] == image[x * width + crop_x + SCANNER_PREVIEW_HEIGHT - 1 - y]);
        }
        // A QR at the center of the visible area survives the crop and rotation.
        memset(image, 255, width * height);
        render(image, (int)width, (int)height, "otpauth://totp/Example:camera-demo?secret=JBSWY3DPEHPK3PXP",
               (int)width / 2, (int)height / 2, 4, false);
        scanner_image_rotate_ccw(image, width, height, rotated);
        assert(quirc_resize(decoder, (int)height, SCANNER_PREVIEW_HEIGHT) == 0);
        totp_account_t account;
        assert(qr_account_decode(decoder, code, data, rotated, height * SCANNER_PREVIEW_HEIGHT, &account) == QR_ACCOUNT_VALID);
        assert(!strcmp(account.account, "camera-demo"));
        totp_account_clear(&account);
    }
    free(rotated);
    if (argc == 2) {
        assert(quirc_resize(decoder, 640, 480) == 0);
        memset(image, 255, 640 * 480);
        render(image, 640, 480, "otpauth://totp/Example:camera-demo?secret=JBSWY3DPEHPK3PXP",
               320, 240, 8, false);
        totp_account_t fixture;
        assert(qr_account_decode(decoder, code, data, image, 640 * 480, &fixture) == QR_ACCOUNT_VALID);
        assert(!strcmp(fixture.issuer, "Example") && !strcmp(fixture.account, "camera-demo"));
        totp_account_clear(&fixture);
        FILE *file = fopen(argv[1], "wb");
        assert(file);
        assert(fprintf(file, "P5\n640 480\n255\n") > 0);
        assert(fwrite(image, 1, 640 * 480, file) == 640 * 480);
        assert(fclose(file) == 0);
    }
    free(code);
    free(data);
    free(image);
    quirc_destroy(decoder);
    puts("PASS: QR decoding, VGA/QVGA pixel-exact counterclockwise rotation, centered crop, malformed/multiple codes and cleared buffers");
    return 0;
}
