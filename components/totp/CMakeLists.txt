idf_component_register(SRCS "totp.c" "provisioning.c" INCLUDE_DIRS "include"
    REQUIRES app_session PRIV_REQUIRES mbedtls)
