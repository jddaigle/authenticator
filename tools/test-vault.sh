#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
lib="${IDF_PATH:-$HOME/esp/esp-idf}/components/mbedtls/mbedtls"
binary=$(mktemp "${TMPDIR:-/tmp}/authenticator-vault-test.XXXXXX")
trap 'unlink "$binary"' EXIT
for test_source in tests/host/vault_test.c tests/host/repository_test.c tests/host/account_test.c; do
    "${CC:-cc}" -std=c11 -Wall -Wextra -Werror -O2 \
        '-DMBEDTLS_CONFIG_FILE="crypto_mbedtls_config.h"' -DMBEDTLS_SHA1_C -DMBEDTLS_SHA512_C \
        -Itests/host -Icomponents/crypto/include -Icomponents/vault/include \
        -Icomponents/storage/include -Icomponents/collection -Icomponents/totp/include -Icomponents/app_session/include -I"$lib/include" -I"$lib/library" \
        components/vault/vault.c components/vault/vault_payload.c components/crypto/vault_crypto.c \
        components/totp/totp.c components/totp/provisioning.c components/app_session/app_session.c \
        "$lib/library/"{md,sha1,sha256,sha512,platform_util,aes,cipher,cipher_wrap,gcm,hkdf,pkcs5,constant_time}.c \
        components/storage/vault_repository.c components/collection/account_model.c "$test_source" -o "$binary"
    "$binary"
done
