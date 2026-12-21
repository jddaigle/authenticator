#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/.."
ulimit -c 0
test_binary=$(mktemp "${TMPDIR:-/tmp}/authenticator-session-test.XXXXXX")
trap 'unlink "$test_binary"' EXIT
compiler="${CC:-cc}"
warnings=(-std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic -Werror)

"$compiler" "${warnings[@]}" -Icomponents/app_session/include \
    components/app_session/app_session.c tests/host/session_test.c -o "$test_binary"
"$test_binary"

"$compiler" "${warnings[@]}" -pthread -Icomponents/app_workers/include -Itests/host \
    components/app_workers/app_workers.c tests/host/freertos_shim.c \
    tests/host/worker_test.c -o "$test_binary"
"$test_binary"

"$compiler" "${warnings[@]}" -pthread -Icomponents/app_session/include \
    -Icomponents/app_workers/include -Icomponents/app_controller/include -Itests/host \
    components/app_session/app_session.c components/app_workers/app_workers.c \
    components/app_controller/app_controller.c tests/host/freertos_shim.c \
    tests/host/controller_test.c -o "$test_binary"
"$test_binary"

"$compiler" "${warnings[@]}" -Icomponents/storage \
    components/storage/sd_presence.c tests/host/sd_presence_test.c -o "$test_binary"
"$test_binary"
