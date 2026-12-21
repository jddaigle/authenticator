#pragma once

#include "vault.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VAULT_FILE_CURRENT,
    VAULT_FILE_BACKUP,
    VAULT_FILE_TEMP,
    VAULT_FILE_COUNT,
} vault_file_t;

typedef enum {
    VAULT_REPO_OK,
    VAULT_REPO_MISSING,
    VAULT_REPO_INVALID,
    VAULT_REPO_AUTH,
    VAULT_REPO_IO,
    VAULT_REPO_FULL,
    VAULT_REPO_READ_ONLY,
    VAULT_REPO_CANCELLED,
    VAULT_REPO_CONFLICT,
    VAULT_REPO_CAPACITY,
} vault_repo_result_t;

// A backend is bound to a single mounted card and one worker job. Each
// callback must check cancellation and card identity, including before
// mutations. stage exclusively creates a new file, writes, syncs and closes.
// The codec creates only a temp file or a current copy during sole-copy recovery.
typedef struct {
    void *context;
    vault_repo_result_t (*exists)(void *, vault_file_t);
    vault_repo_result_t (*read)(void *, vault_file_t, uint8_t *, size_t, size_t *);
    vault_repo_result_t (*stage)(void *, vault_file_t, const uint8_t *, size_t);
    vault_repo_result_t (*rename)(void *, vault_file_t, vault_file_t);
    vault_repo_result_t (*remove)(void *, vault_file_t);
} vault_repository_t;

typedef struct {
    uint8_t *file;
    size_t file_capacity;
    uint8_t *plain;
    size_t plain_capacity;
} vault_repo_workspace_t;

typedef enum {
    VAULT_ARTIFACT_ABSENT,
    VAULT_ARTIFACT_MALFORMED,
    VAULT_ARTIFACT_UNVERIFIED,
    VAULT_ARTIFACT_VERIFIED,
    VAULT_ARTIFACT_AUTH_FAILED,
} vault_artifact_state_t;

typedef struct {
    vault_artifact_state_t state;
    vault_info_t info;
} vault_artifact_t;

typedef struct {
    vault_artifact_t files[VAULT_FILE_COUNT];
} vault_repo_inventory_t;

// Read-only inspection. Without a DEK, metadata is untrusted. A verified
// artifact is only verified under the supplied DEK, not necessarily fresh.
vault_repo_result_t vault_repo_scan(const vault_repository_t *repo,
    vault_repo_workspace_t *workspace, const uint8_t *dek, vault_repo_inventory_t *inventory);

// Initialize only when all three paths are absent (previous_mac == NULL).
// Otherwise previous_mac is the exact manifest of the previously opened
// current snapshot. A staged artifact blocks regular saves.
vault_repo_result_t vault_repo_save(const vault_repository_t *repo,
    vault_repo_workspace_t *workspace, const uint8_t dek[VAULT_KEY_BYTES],
    const uint8_t *candidate, size_t length, const uint8_t *previous_mac);

// Explicitly restore the selected authenticated backup or temporary snapshot.
// expected_mac binds the user's confirmation to the exact verified contents.
// All buffers must be disjoint. The DEK and scratch memory remain caller-owned.
vault_repo_result_t vault_repo_restore(const vault_repository_t *repo,
    vault_repo_workspace_t *workspace, const uint8_t dek[VAULT_KEY_BYTES],
    vault_file_t source, const uint8_t expected_mac[VAULT_MANIFEST_BYTES]);

// Explicitly keep the authenticated current snapshot and discard abandoned
// staging. This permits a subsequent save after an interrupted update.
vault_repo_result_t vault_repo_discard_temp(const vault_repository_t *repo,
    vault_repo_workspace_t *workspace, const uint8_t dek[VAULT_KEY_BYTES],
    const uint8_t expected_current_mac[VAULT_MANIFEST_BYTES]);

#ifdef __cplusplus
}
#endif
