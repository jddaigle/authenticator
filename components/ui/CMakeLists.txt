idf_component_register(SRCS "ui.c" "panel_tests.c" "crypto_tests.c" "collection_ui.c" "account_ui.c" "account_name_font.c" "scan_ui.c" INCLUDE_DIRS "include" REQUIRES app_session PRIV_REQUIRES keyboard scanner collection lvgl__lvgl board storage esp_app_format esp_partition spi_flash esp_hw_support esp_system nvs_flash totp crypto app_workers esp_timer bootloader_support)

# A custom target runs on every build, even when CMake does not reconfigure.
set(build_timestamp_header "${CMAKE_CURRENT_BINARY_DIR}/firmware_build_timestamp.h")
add_custom_target(authenticator_build_timestamp
    COMMAND "${CMAKE_COMMAND}" "-DOUTPUT=${build_timestamp_header}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/write_build_timestamp.cmake"
    BYPRODUCTS "${build_timestamp_header}"
    VERBATIM)
add_dependencies(${COMPONENT_LIB} authenticator_build_timestamp)
target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
