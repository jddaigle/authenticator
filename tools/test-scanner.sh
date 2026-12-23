#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
lib="${IDF_PATH:-$HOME/esp/esp-idf}/components/mbedtls/mbedtls"
qr=managed_components/espressif__quirc/quirc/lib
encoder=managed_components/lvgl__lvgl/src/extra/libs/qrcode
binary=$(mktemp "${TMPDIR:-/tmp}/authenticator-scanner-test.XXXXXX")
trap 'unlink "$binary"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -O2 \
    -DLV_CONF_SKIP -DLV_USE_LOG=0 -DQUIRC_FLOAT_TYPE=float -DQUIRC_USE_TGMATH \
    '-DMBEDTLS_CONFIG_FILE="crypto_mbedtls_config.h"' -DMBEDTLS_SHA1_C -DMBEDTLS_SHA512_C \
    -Itests/host -Icomponents/scanner/include -Icomponents/crypto/include \
    -Icomponents/totp/include -Icomponents/app_session/include -I"$qr" -I"$encoder" \
    -Icomponents/collection/include -Icomponents/app_controller/include -Icomponents/app_workers/include \
    -I"$lib/include" -I"$lib/library" components/scanner/qr_account.c components/scanner/scanner_image.c \
    components/collection/recovery_encoding.c \
    components/totp/totp.c components/totp/provisioning.c components/app_session/app_session.c \
    components/crypto/vault_crypto.c "$lib/library/"{md,sha1,sha256,sha512,platform_util,aes,cipher,cipher_wrap,gcm,hkdf,pkcs5,constant_time}.c \
    "$qr/"{quirc,decode,identify,version_db}.c "$encoder/qrcodegen.c" tests/host/scanner_test.c -lm -o "$binary"
"$binary" "$@"
