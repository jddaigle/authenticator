idf_component_register(SRCS "storage.c" INCLUDE_DIRS "include"
    PRIV_REQUIRES app_workers board fatfs sdmmc nvs_flash)
