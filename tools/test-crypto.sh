#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
lib="${IDF_PATH:-$HOME/esp/esp-idf}/components/mbedtls/mbedtls"
binary=$(mktemp "${TMPDIR:-/tmp}/authenticator-crypto-test.XXXXXX")
trap 'unlink "$binary"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -O2 \
    '-DMBEDTLS_CONFIG_FILE="crypto_mbedtls_config.h"' \
    -Itests/host -Icomponents/crypto/include -I"$lib/include" -I"$lib/library" \
    components/crypto/vault_crypto.c components/crypto/vault_crypto_diagnostic.c \
    "$lib/library/"{md,sha256,platform_util,aes,cipher,cipher_wrap,gcm,hkdf,pkcs5,constant_time}.c \
    tests/host/crypto_test.c -o "$binary"
"$binary"
