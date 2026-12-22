#include "vault_repository.h"

#include <string.h>

static vault_repo_result_t map_result(vault_result_t result)
{
    switch (result) {
    case VAULT_OK: return VAULT_REPO_OK;
    case VAULT_AUTH_FAILED:
    case VAULT_INTEGRITY_FAILED: return VAULT_REPO_AUTH;
    case VAULT_CAPACITY: return VAULT_REPO_CAPACITY;
    case VAULT_CRYPTO_ERROR: return VAULT_REPO_IO;
    default: return VAULT_REPO_INVALID;
    }
}

static bool valid_workspace(const vault_repository_t *repo, const vault_repo_workspace_t *workspace)
{
    return repo && repo->exists && repo->read && repo->stage && repo->rename && repo->remove &&
           workspace && workspace->file && workspace->file_capacity &&
           workspace->file_capacity <= VAULT_MAX_FILE;
}

static vault_repo_result_t verify(const uint8_t *data, size_t length, const uint8_t *dek,
                                  vault_repo_workspace_t *workspace, vault_info_t *info)
{
    return map_result(vault_verify(data, length, dek, workspace->plain,
                                  workspace->plain_capacity, info));
}

static vault_repo_result_t read_verified(const vault_repository_t *repo, vault_repo_workspace_t *workspace,
    vault_file_t file, const uint8_t *dek, const uint8_t *expected_mac, size_t *length, vault_info_t *info)
{
    vault_repo_result_t result = repo->read(repo->context, file, workspace->file,
                                           workspace->file_capacity, length);
    if (result != VAULT_REPO_OK) return result;
    if (*length > workspace->file_capacity) return VAULT_REPO_INVALID;
    result = verify(workspace->file, *length, dek, workspace, info);
    if (result == VAULT_REPO_OK && expected_mac &&
        !vault_manifest_equal(workspace->file + *length - VAULT_MANIFEST_BYTES, expected_mac))
        return VAULT_REPO_CONFLICT;
    return result;
}

vault_repo_result_t vault_repo_scan(const vault_repository_t *repo,
    vault_repo_workspace_t *workspace, const uint8_t *dek, vault_repo_inventory_t *inventory)
{
    if (!valid_workspace(repo, workspace) || !inventory ||
        (dek && (!workspace->plain || !workspace->plain_capacity))) return VAULT_REPO_INVALID;
    memset(inventory, 0, sizeof(*inventory));
    for (unsigned i = 0; i < VAULT_FILE_COUNT; i++) {
        size_t length;
        vault_artifact_t *artifact = &inventory->files[i];
        vault_repo_result_t result = repo->read(repo->context, (vault_file_t)i,
            workspace->file, workspace->file_capacity, &length);
        if (result == VAULT_REPO_MISSING) continue;
        if (result == VAULT_REPO_OK) {
            result = length <= workspace->file_capacity ?
                map_result(vault_inspect(workspace->file, length, &artifact->info)) : VAULT_REPO_INVALID;
            if (result == VAULT_REPO_OK && dek)
                result = verify(workspace->file, length, dek, workspace, &artifact->info);
        }
        switch (result) {
        case VAULT_REPO_OK:
            artifact->state = dek ? VAULT_ARTIFACT_VERIFIED : VAULT_ARTIFACT_UNVERIFIED;
            break;
        case VAULT_REPO_INVALID:
            artifact->state = VAULT_ARTIFACT_MALFORMED;
            break;
        case VAULT_REPO_AUTH:
            artifact->state = VAULT_ARTIFACT_AUTH_FAILED;
            break;
        default:
            return result;
        }
    }
    return VAULT_REPO_OK;
}

static vault_repo_result_t remove_if_present(const vault_repository_t *repo, vault_file_t file)
{
    vault_repo_result_t result = repo->exists(repo->context, file);
    if (result == VAULT_REPO_MISSING) return VAULT_REPO_OK;
    if (result != VAULT_REPO_OK) return result;
    return repo->remove(repo->context, file);
}

// A verified current and temporary snapshot exist here. Remove the old
// backup, rotate current to backup, verify it, then promote temporary.
static vault_repo_result_t rotate(const vault_repository_t *repo, vault_repo_workspace_t *workspace,
    const uint8_t *dek, const uint8_t *current_mac)
{
    vault_repo_result_t result = remove_if_present(repo, VAULT_FILE_BACKUP);
    if (result == VAULT_REPO_OK)
        result = repo->rename(repo->context, VAULT_FILE_CURRENT, VAULT_FILE_BACKUP);
    if (result == VAULT_REPO_OK) {
        size_t length;
        vault_info_t info;
        result = read_verified(repo, workspace, VAULT_FILE_BACKUP, dek, current_mac, &length, &info);
    }
    return result;
}

static vault_repo_result_t promote(const vault_repository_t *repo, vault_repo_workspace_t *workspace,
    const uint8_t *dek, const uint8_t *candidate_mac)
{
    vault_repo_result_t result = repo->rename(repo->context, VAULT_FILE_TEMP, VAULT_FILE_CURRENT);
    if (result == VAULT_REPO_OK) {
        size_t length;
        vault_info_t info;
        result = read_verified(repo, workspace, VAULT_FILE_CURRENT, dek, candidate_mac, &length, &info);
    }
    return result;
}

// If temporary is the only verified copy, do not rename it away. Create
// and verify current while temporary remains available, then remove temporary.
static vault_repo_result_t copy_sole_temp(const vault_repository_t *repo,
    vault_repo_workspace_t *workspace, const uint8_t *dek, const uint8_t *candidate_mac)
{
    size_t length;
    vault_info_t info;
    vault_repo_result_t result = read_verified(repo, workspace, VAULT_FILE_TEMP, dek,
                                               candidate_mac, &length, &info);
    if (result == VAULT_REPO_OK)
        result = repo->stage(repo->context, VAULT_FILE_CURRENT, workspace->file, length);
    if (result == VAULT_REPO_OK)
        result = read_verified(repo, workspace, VAULT_FILE_CURRENT, dek, candidate_mac, &length, &info);
    if (result == VAULT_REPO_OK) result = repo->remove(repo->context, VAULT_FILE_TEMP);
    return result;
}

vault_repo_result_t vault_repo_save(const vault_repository_t *repo,
    vault_repo_workspace_t *workspace, const uint8_t dek[VAULT_KEY_BYTES],
    const uint8_t *candidate, size_t length, const uint8_t *previous_mac)
{
    if (!valid_workspace(repo, workspace) || !dek || !candidate ||
        !workspace->plain || !workspace->plain_capacity) return VAULT_REPO_INVALID;
    if (length > workspace->file_capacity) return VAULT_REPO_CAPACITY;
    vault_info_t next;
    vault_repo_result_t result = verify(candidate, length, dek, workspace, &next);
    if (result != VAULT_REPO_OK) return result;

    result = repo->exists(repo->context, VAULT_FILE_TEMP);
    if (result != VAULT_REPO_MISSING) return result == VAULT_REPO_OK ? VAULT_REPO_CONFLICT : result;

    if (previous_mac) {
        size_t current_length;
        vault_info_t current;
        result = read_verified(repo, workspace, VAULT_FILE_CURRENT, dek, previous_mac, &current_length, &current);
        if (result != VAULT_REPO_OK) return result;
        if (memcmp(current.id, next.id, VAULT_ID_BYTES) || current.sequence == UINT64_MAX ||
            next.sequence != current.sequence + 1 || next.generation < current.generation ||
            next.generation - current.generation > 1) return VAULT_REPO_CONFLICT;
    } else {
        if (next.sequence != 1 || next.generation != 1) return VAULT_REPO_CONFLICT;
        for (unsigned i = 0; i < VAULT_FILE_TEMP; i++) {
            result = repo->exists(repo->context, (vault_file_t)i);
            if (result != VAULT_REPO_MISSING) return result == VAULT_REPO_OK ? VAULT_REPO_CONFLICT : result;
        }
    }

    result = repo->stage(repo->context, VAULT_FILE_TEMP, candidate, length);
    if (result != VAULT_REPO_OK) return result;
    size_t staged_length;
    vault_info_t staged;
    const uint8_t *candidate_mac = candidate + length - VAULT_MANIFEST_BYTES;
    result = read_verified(repo, workspace, VAULT_FILE_TEMP, dek, candidate_mac, &staged_length, &staged);
    if (result != VAULT_REPO_OK) return result;
    if (staged_length != length || memcmp(workspace->file, candidate, length)) return VAULT_REPO_CONFLICT;

    if (previous_mac) {
        result = rotate(repo, workspace, dek, previous_mac);
        if (result != VAULT_REPO_OK) return result;
    }
    if (!previous_mac) return copy_sole_temp(repo, workspace, dek, candidate_mac);
    return promote(repo, workspace, dek, candidate_mac);
}

vault_repo_result_t vault_repo_restore(const vault_repository_t *repo,
    vault_repo_workspace_t *workspace, const uint8_t dek[VAULT_KEY_BYTES],
    vault_file_t source, const uint8_t expected_mac[VAULT_MANIFEST_BYTES])
{
    if (!valid_workspace(repo, workspace) || !dek || !expected_mac ||
        !workspace->plain || !workspace->plain_capacity ||
        (source != VAULT_FILE_BACKUP && source != VAULT_FILE_TEMP)) return VAULT_REPO_INVALID;
    size_t length;
    vault_info_t selected;
    vault_repo_result_t result = read_verified(repo, workspace, source, dek, expected_mac, &length, &selected);
    if (result != VAULT_REPO_OK) return result;

    // The explicit choice of backup authorizes replacing an abandoned temp.
    // The verified backup remains intact throughout staging and readback.
    if (source == VAULT_FILE_BACKUP) {
        result = remove_if_present(repo, VAULT_FILE_TEMP);
        if (result != VAULT_REPO_OK) return result;
        result = repo->stage(repo->context, VAULT_FILE_TEMP, workspace->file, length);
        if (result != VAULT_REPO_OK) return result;
        result = read_verified(repo, workspace, VAULT_FILE_TEMP, dek, expected_mac, &length, &selected);
        if (result != VAULT_REPO_OK) return result;
    }

    vault_info_t current;
    bool current_verified = false;
    result = read_verified(repo, workspace, VAULT_FILE_CURRENT, dek, NULL, &length, &current);
    if (result == VAULT_REPO_OK) {
        current_verified = true;
        // Preserve a verified current as the next backup.
        if (memcmp(current.id, selected.id, VAULT_ID_BYTES)) return VAULT_REPO_CONFLICT;
        uint8_t current_mac[VAULT_MANIFEST_BYTES];
        memcpy(current_mac, workspace->file + length - sizeof(current_mac), sizeof(current_mac));
        result = rotate(repo, workspace, dek, current_mac);
    } else if (result == VAULT_REPO_INVALID || result == VAULT_REPO_AUTH) {
        // Explicit restore replaces an unreadable/authentication-failed current.
        // The selected temporary snapshot and any backup remain intact.
        result = remove_if_present(repo, VAULT_FILE_CURRENT);
    } else if (result == VAULT_REPO_MISSING) {
        result = VAULT_REPO_OK;
    }
    if (result != VAULT_REPO_OK) return result;
    if (source == VAULT_FILE_TEMP && !current_verified)
        return copy_sole_temp(repo, workspace, dek, expected_mac);
    return promote(repo, workspace, dek, expected_mac);
}

vault_repo_result_t vault_repo_discard_temp(const vault_repository_t *repo,
    vault_repo_workspace_t *workspace, const uint8_t dek[VAULT_KEY_BYTES],
    const uint8_t expected_current_mac[VAULT_MANIFEST_BYTES])
{
    if (!valid_workspace(repo, workspace) || !dek || !expected_current_mac ||
        !workspace->plain || !workspace->plain_capacity) return VAULT_REPO_INVALID;
    size_t length;
    vault_info_t info;
    vault_repo_result_t result = read_verified(repo, workspace, VAULT_FILE_CURRENT,
                                               dek, expected_current_mac, &length, &info);
    if (result == VAULT_REPO_OK) result = remove_if_present(repo, VAULT_FILE_TEMP);
    return result;
}
