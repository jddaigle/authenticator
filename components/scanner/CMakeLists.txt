idf_component_register(SRCS "scanner.c" "qr_account.c" INCLUDE_DIRS "include"
    REQUIRES app_workers totp PRIV_REQUIRES board crypto esp_timer heap)
