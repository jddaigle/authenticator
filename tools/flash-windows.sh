#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."

port=${1:-COM6}
build_dir=build-test-root
if ! grep -qx 'CONFIG_AUTHENTICATOR_TEST_ROOT=y' "$build_dir/sdkconfig" 2>/dev/null; then
    echo 'Set up build-test-root/sdkconfig using docs/collection-setup.md first.' >&2
    exit 1
fi

# Run the serial uploader on Windows while keeping the ESP-IDF build in WSL.
win_temp=$(py.exe -c 'import tempfile; print(tempfile.gettempdir())' | tr -d '\r')
win_venv=$(wslpath -u "$win_temp\\authenticator-esptool\\Scripts\\python.exe")
windows_python=(py.exe)
if [[ -f "$win_venv" ]]; then
    windows_python=("$win_venv")
fi
if ! "${windows_python[@]}" -m esptool version >/dev/null 2>&1; then
    echo 'Install esptool on Windows with: py -m pip install esptool==4.14.0' >&2
    exit 1
fi

./tools/idf.sh -B "$build_dir" -D SDKCONFIG="$PWD/$build_dir/sdkconfig" build
if ! "${windows_python[@]}" -c '
import sys
from serial.tools.list_ports import comports
target = sys.argv[1].upper()
sys.exit(not any(p.device.upper() == target and (p.vid, p.pid) == (0x303A, 0x1001) for p in comports()))
' "$port"; then
    echo "ESP32 USB Serial/JTAG is unavailable on $port. Hold BOOT, tap RESET, and release BOOT before retrying." >&2
    exit 1
fi

cd "$build_dir"
exec "${windows_python[@]}" -m esptool --chip esp32s3 --port "$port" --baud 460800 \
    --before default_reset --after hard_reset write_flash @flash_args
