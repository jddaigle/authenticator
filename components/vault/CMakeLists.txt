idf_component_register(SRCS "vault.c" "vault_payload.c" INCLUDE_DIRS "include"
    REQUIRES crypto totp)
