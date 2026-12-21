#pragma once

#include "storage_vault.h"

vault_repo_result_t sd_vault_guard(const storage_vault_binding_t *binding, bool write);
void sd_vault_bind(storage_vault_binding_t *binding, vault_repository_t *repo);
