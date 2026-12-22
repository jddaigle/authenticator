#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
lib="${IDF_PATH:-$HOME/esp/esp-idf}/components/mbedtls/mbedtls"
binary=$(mktemp "${TMPDIR:-/tmp}/authenticator-collection-test.XXXXXX")
trap 'unlink "$binary"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -O2 \
    '-DMBEDTLS_CONFIG_FILE="crypto_mbedtls_config.h"' \
    -Itests/host -Icomponents/collection/include -Icomponents/storage/include -Icomponents/crypto/include \
    -Icomponents/totp/include -Icomponents/app_controller/include -Icomponents/app_session/include -Icomponents/app_workers/include \
    -I"$lib/include" -I"$lib/library" components/storage/pin_retry_policy.c \
    components/collection/recovery_encoding.c components/crypto/vault_crypto.c \
    "$lib/library/"{md,sha256,platform_util,aes,cipher,cipher_wrap,gcm,hkdf,pkcs5,constant_time}.c \
    tests/host/collection_test.c -o "$binary"
"$binary"
