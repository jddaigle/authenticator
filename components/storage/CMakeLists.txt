idf_component_register(SRCS "storage.c" "sd_volume.c" "sd_monitor.c" "sd_presence.c" INCLUDE_DIRS "include"
    PRIV_REQUIRES app_controller app_workers board esp_timer fatfs sdmmc nvs_flash)
