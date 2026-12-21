idf_component_register(SRCS "vault_crypto.c" "vault_crypto_esp.c" "vault_crypto_diagnostic.c" INCLUDE_DIRS "include"
    PRIV_REQUIRES mbedtls bootloader_support esp_hw_support efuse)
