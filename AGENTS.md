# Firmware workspace

Work in the current checkout. Ask before creating another checkout or
worktree, or if the branch or existing changes conflict with the task.

## Scope and architecture

Target only Waveshare ESP32-S3-Touch-LCD-3.5B Type B. Check wiring and
panel changes against the pinned example and schematics linked in README.md.
Keep pin assignments, bus setup and LVGL driver callbacks in
`components/board`. Keep widgets in `ui`, filesystem access in `storage`
and startup in `main`. Only the main task should call LVGL.
The `totp` component implements account provisioning validation and TOTP.
The `crypto` component provides vetted library primitives and explicit entropy
and device-root providers. Vault serialization is separate.
Keep the README roadmap separate from the diagnostic firmware.

## Build and review

Use ESP-IDF v5.5.7, Python 3.12, CMake, Ninja and LVGL 8.4.0.
Install the ESP32-S3 tools as described in README.md. Run
`./tools/idf.sh build` and `./tools/idf.sh size` from the root.
For a defaults check, preserve any existing local sdkconfig outside the
project, then run `./tools/idf.sh fullclean build`. Review dependency
changes in the component manifests and dependencies.lock together.
Edit sdkconfig.defaults and partitions.csv for shared settings. Keep
generated sdkconfig, build outputs and managed_components out of Git.

Report compile results separately from physical tests. Follow README.md
for display colors, tap counting and card-present/card-absent checks.
Never auto-format media or print card contents. Keep the device offline,
never embed credentials or cryptographic secrets, and use maintained
libraries for future cryptography. Leave secure boot and flash encryption
disabled in development. Do not burn eFuses.
