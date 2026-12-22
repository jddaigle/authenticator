#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
binary=$(mktemp "${TMPDIR:-/tmp}/authenticator-keyboard-test.XXXXXX")
trap 'unlink "$binary"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -O2 \
    -Itests/host/keyboard -Itests/host -Icomponents/keyboard/include -Icomponents/crypto/include \
    components/keyboard/keyboard.c tests/host/keyboard_test.c -o "$binary"
"$binary"
