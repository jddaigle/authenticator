#!/usr/bin/env bash
set -e
cd "$(dirname "$0")/.."
source "${IDF_PATH:-$HOME/esp/esp-idf}/export.sh"
exec idf.py "$@"
