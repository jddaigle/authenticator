#pragma once

#include "app_workers.h"
#include "vault_repository.h"

// Storage worker only. Keep this binding local to the handler; it expires
// at end. Call end after a successful begin. No borrowed buffers may be passed through the worker mailbox.
typedef struct {
    const app_work_job_t *job;
    uint64_t attachment;
    char directory[24];
} storage_vault_binding_t;

vault_repo_result_t storage_vault_begin(storage_vault_binding_t *binding,
    const app_work_job_t *job, uint64_t attachment, vault_repository_t *repo);
void storage_vault_end(storage_vault_binding_t *binding);
