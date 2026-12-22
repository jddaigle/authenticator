idf_component_register(SRCS "storage.c" "sd_volume.c" "sd_monitor.c" "sd_presence.c" "vault_repository.c" "sd_vault.c" "sd_vault_test.c" "pin_retry.c" "pin_retry_policy.c" INCLUDE_DIRS "include"
    REQUIRES vault app_workers
    PRIV_REQUIRES app_controller board esp_timer fatfs sdmmc nvs_flash)
