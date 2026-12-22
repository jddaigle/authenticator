#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
binary=$(mktemp "${TMPDIR:-/tmp}/authenticator-display-test.XXXXXX")
trap 'unlink "$binary"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -O2 -Icomponents/board/include \
    components/board/board_display.c tests/host/display_test.c -o "$binary"
"$binary"
