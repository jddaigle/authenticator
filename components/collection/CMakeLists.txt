idf_component_register(SRCS "collection.c" "recovery_encoding.c" "account_model.c" INCLUDE_DIRS "include"
    REQUIRES app_controller storage vault crypto PRIV_REQUIRES scanner esp_timer heap)
