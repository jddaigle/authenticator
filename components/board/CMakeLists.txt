idf_component_register(SRCS "board.c" "board_status.c" "board_camera.c" "board_display.c" INCLUDE_DIRS "include"
    REQUIRES esp_driver_sdmmc
    PRIV_REQUIRES crypto esp_driver_gpio esp_driver_ledc esp_driver_i2c esp_driver_spi esp_lcd esp_timer)
