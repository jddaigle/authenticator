#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mbedtls="${IDF_PATH:-$HOME/esp/esp-idf}/components/mbedtls/mbedtls"
test_binary=$(mktemp "${TMPDIR:-/tmp}/authenticator-totp-test.XXXXXX")
trap 'unlink "$test_binary"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -O2 \
    '-DMBEDTLS_CONFIG_FILE="totp_mbedtls_config.h"' \
    -Itests/host -Icomponents/totp/include -Icomponents/totp -Icomponents/app_session/include \
    -I"$mbedtls/include" -I"$mbedtls/library" \
    components/totp/totp.c components/totp/provisioning.c components/totp/totp_diagnostic.c components/app_session/app_session.c \
    "$mbedtls/library/md.c" "$mbedtls/library/sha1.c" "$mbedtls/library/sha256.c" \
    "$mbedtls/library/sha512.c" "$mbedtls/library/platform_util.c" \
    tests/host/totp_test.c -o "$test_binary"
"$test_binary"
