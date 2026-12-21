idf_component_register(SRCS "app_controller.c" INCLUDE_DIRS "include"
    REQUIRES app_session app_workers PRIV_REQUIRES esp_timer)
