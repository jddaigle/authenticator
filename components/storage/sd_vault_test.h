#pragma once
#include "vault_repository.h"

// Public synthetic fixtures, isolated from the actual root-level vault.
vault_repo_result_t sd_vault_test(const vault_repository_t *repo);
