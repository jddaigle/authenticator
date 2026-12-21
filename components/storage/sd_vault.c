#include "sd_vault.h"

#include <stdio.h>
#include "ff.h"

enum { IO_CHUNK = 4096 };

static bool path_for(const storage_vault_binding_t *binding, vault_file_t file, char path[40])
{
    static const char *const names[] = {"vault.dat", "vault.bak", "vault.tmp"};
    if ((unsigned)file >= VAULT_FILE_COUNT) return false;
    int length = snprintf(path, 40, "%s%s", binding->directory, names[file]);
    return length > 0 && length < 40;
}

static vault_repo_result_t map_fat(FRESULT result)
{
    switch (result) {
    case FR_OK: return VAULT_REPO_OK;
    case FR_NO_FILE: return VAULT_REPO_MISSING;
    case FR_EXIST: return VAULT_REPO_CONFLICT;
    case FR_WRITE_PROTECTED: return VAULT_REPO_READ_ONLY;
    case FR_NOT_ENOUGH_CORE: return VAULT_REPO_CAPACITY;
    default: return VAULT_REPO_IO;
    }
}

static vault_repo_result_t exists(void *context, vault_file_t file)
{
    storage_vault_binding_t *binding = context;
    char path[40];
    if (!path_for(binding, file, path)) return VAULT_REPO_INVALID;
    vault_repo_result_t result = sd_vault_guard(binding, false);
    if (result != VAULT_REPO_OK) return result;
    FILINFO info;
    result = map_fat(f_stat(path, &info));
    if (result == VAULT_REPO_OK && (info.fattrib & AM_DIR)) return VAULT_REPO_CONFLICT;
    return result;
}

static vault_repo_result_t read_file(void *context, vault_file_t name, uint8_t *data,
                                     size_t capacity, size_t *length)
{
    storage_vault_binding_t *binding = context;
    char path[40];
    *length = 0;
    if (!path_for(binding, name, path)) return VAULT_REPO_INVALID;
    vault_repo_result_t result = sd_vault_guard(binding, false);
    if (result != VAULT_REPO_OK) return result;
    FILINFO info;
    result = map_fat(f_stat(path, &info));
    if (result != VAULT_REPO_OK) return result;
    if ((info.fattrib & AM_DIR) || info.fsize > VAULT_MAX_FILE) return VAULT_REPO_INVALID;
    if (info.fsize > capacity) return VAULT_REPO_CAPACITY;
    FIL file;
    result = map_fat(f_open(&file, path, FA_READ));
    if (result != VAULT_REPO_OK) return result;
    size_t size = (size_t)info.fsize;
    if (f_size(&file) != info.fsize) result = VAULT_REPO_CONFLICT;
    for (size_t offset = 0; offset < size && result == VAULT_REPO_OK;) {
        result = sd_vault_guard(binding, false);
        if (result != VAULT_REPO_OK) break;
        UINT amount = size - offset > IO_CHUNK ? IO_CHUNK : (UINT)(size - offset);
        UINT count = 0;
        result = map_fat(f_read(&file, data + offset, amount, &count));
        if (result == VAULT_REPO_OK && count != amount) result = VAULT_REPO_IO;
        offset += count;
    }
    FRESULT closed = f_close(&file);
    if (result == VAULT_REPO_OK) result = map_fat(closed);
    if (result == VAULT_REPO_OK) result = sd_vault_guard(binding, false);
    if (result == VAULT_REPO_OK) *length = size;
    return result;
}

static vault_repo_result_t stage(void *context, vault_file_t name, const uint8_t *data, size_t length)
{
    storage_vault_binding_t *binding = context;
    char path[40];
    if ((name != VAULT_FILE_TEMP && name != VAULT_FILE_CURRENT) || !length || length > VAULT_MAX_FILE ||
        !path_for(binding, name, path)) return VAULT_REPO_INVALID;
    vault_repo_result_t result = sd_vault_guard(binding, true);
    if (result != VAULT_REPO_OK) return result;
    FIL file;
    result = map_fat(f_open(&file, path, FA_WRITE | FA_CREATE_NEW));
    if (result != VAULT_REPO_OK) return result;
    for (size_t offset = 0; offset < length && result == VAULT_REPO_OK;) {
        result = sd_vault_guard(binding, true);
        if (result != VAULT_REPO_OK) break;
        UINT amount = length - offset > IO_CHUNK ? IO_CHUNK : (UINT)(length - offset);
        UINT count = 0;
        result = map_fat(f_write(&file, data + offset, amount, &count));
        if (result == VAULT_REPO_OK && count != amount) result = VAULT_REPO_FULL;
        offset += count;
    }
    if (result == VAULT_REPO_OK) result = sd_vault_guard(binding, true);
    if (result == VAULT_REPO_OK) result = map_fat(f_sync(&file));
    // Even on failure, close the handle. Disk writes remain guarded against
    // cancellation and removal, including any implicit sync during close.
    FRESULT closed = f_close(&file);
    if (result == VAULT_REPO_OK) result = map_fat(closed);
    if (result == VAULT_REPO_OK) result = sd_vault_guard(binding, true);
    return result;
}

static vault_repo_result_t rename_file(void *context, vault_file_t source, vault_file_t destination)
{
    storage_vault_binding_t *binding = context;
    char from[40], to[40];
    if (!path_for(binding, source, from) || !path_for(binding, destination, to))
        return VAULT_REPO_INVALID;
    vault_repo_result_t result = sd_vault_guard(binding, true);
    if (result == VAULT_REPO_OK) result = map_fat(f_rename(from, to));
    if (result == VAULT_REPO_OK) result = sd_vault_guard(binding, true);
    return result;
}

static vault_repo_result_t remove_file(void *context, vault_file_t name)
{
    storage_vault_binding_t *binding = context;
    char path[40];
    if (!path_for(binding, name, path)) return VAULT_REPO_INVALID;
    vault_repo_result_t result = exists(context, name);
    if (result == VAULT_REPO_OK) result = sd_vault_guard(binding, true);
    if (result == VAULT_REPO_OK) result = map_fat(f_unlink(path));
    if (result == VAULT_REPO_OK) result = sd_vault_guard(binding, true);
    return result;
}

void sd_vault_bind(storage_vault_binding_t *binding, vault_repository_t *repo)
{
    *repo = (vault_repository_t){
        .context = binding, .exists = exists, .read = read_file, .stage = stage,
        .rename = rename_file, .remove = remove_file,
    };
}
