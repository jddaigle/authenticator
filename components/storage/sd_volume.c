#include "sd_volume.h"

#include <stdio.h>
#include <stdlib.h>
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "sd_vault.h"
#include "sd_vault_test.h"
#include "vault_crypto_esp.h"
#include "pin_retry.h"
#include <string.h>
#include "board.h"
#include "diskio_impl.h"
#include "esp_timer.h"
#include "ff.h"
#include "sd_protocol_defs.h"
#include "sdmmc_cmd.h"

enum { STATUS_TIMEOUT_MS = 100 };

#if !FF_USE_LFN
#error "MicroSD vault inspection requires FATFS long filenames. Regenerate sdkconfig from sdkconfig.defaults."
#endif

static struct {
    sdmmc_card_t card;
    FATFS fs;
    BYTE drive;
    char root[4];
    bool host_up;
    bool io_failed;
    bool inventory_dirty;
    const app_work_job_t *write_job;
    storage_sd_snapshot_t snapshot;
} volume = {.drive = FF_DRV_NOT_USED};

static uint64_t next_attachment;
static portMUX_TYPE health_lock = portMUX_INITIALIZER_UNLOCKED;
static uint64_t health_attachment;
static uint64_t health_checked_ms;

static void record_health(uint64_t attachment)
{
    uint64_t now = (uint64_t)esp_timer_get_time() / 1000;
    portENTER_CRITICAL(&health_lock);
    health_attachment = attachment;
    health_checked_ms = now;
    portEXIT_CRITICAL(&health_lock);
}

bool sd_volume_health(uint64_t attachment, uint64_t *checked_at_ms)
{
    portENTER_CRITICAL(&health_lock);
    bool matches = attachment != 0 && attachment == health_attachment;
    if (matches) *checked_at_ms = health_checked_ms;
    portEXIT_CRITICAL(&health_lock);
    return matches;
}
_Static_assert(sizeof(sd_volume_result_t) <= APP_WORK_BYTES, "SD result must fit the worker mailbox");

static storage_sd_snapshot_t snapshot_for(storage_sd_state_t state, esp_err_t error)
{
    return (storage_sd_snapshot_t){
        .state = state,
        .error = error,
        .write = ESP_ERR_NOT_FINISHED,
        .read = ESP_ERR_NOT_FINISHED,
        .cleanup = ESP_ERR_NOT_FINISHED,
    };
}

static esp_err_t command(uint32_t opcode, uint32_t arg, int flags, sdmmc_response_t *response)
{
    sdmmc_command_t cmd = {
        .opcode = opcode,
        .arg = arg,
        .flags = flags,
        .timeout_ms = STATUS_TIMEOUT_MS,
    };
    esp_err_t err = volume.card.host.do_transaction(volume.card.host.slot, &cmd);
    if (err == ESP_OK) {
        err = cmd.error;
    }
    if (err == ESP_OK && response != NULL) {
        memcpy(*response, cmd.response, sizeof(*response));
    }
    return err;
}

static esp_err_t card_status(void)
{
    sdmmc_response_t response;
    esp_err_t err = command(MMC_SEND_STATUS, MMC_ARG_RCA(volume.card.rca),
                            SCF_CMD_AC | SCF_RSP_R1, &response);
    if (err != ESP_OK) {
        return err;
    }
    if (MMC_R1_CURRENT_STATE(response) != MMC_R1_CURRENT_STATE_TRAN ||
        !(response[0] & MMC_R1_READY_FOR_DATA)) {
        return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
}

static bool link_healthy(void)
{
    if (volume.io_failed || card_status() != ESP_OK) {
        volume.io_failed = true;
        record_health(0);
        return false;
    }
    record_health(volume.snapshot.attachment);
    return true;
}

static esp_err_t read_protection(bool *read_only)
{
    // SEND_CSD is addressed in standby. Re-select the same card before I/O.
    esp_err_t err = command(MMC_SELECT_CARD, 0, SCF_CMD_AC | SCF_RSP_R0, NULL);
    if (err != ESP_OK) {
        return err;
    }
    sdmmc_response_t csd;
    const uint32_t rca = MMC_ARG_RCA(volume.card.rca);
    esp_err_t csd_err = command(MMC_SEND_CSD, rca, SCF_CMD_AC | SCF_RSP_R2, &csd);
    err = command(MMC_SELECT_CARD, rca, SCF_CMD_AC | SCF_RSP_R1, NULL);
    if (err != ESP_OK) {
        return err;
    }
    if (csd_err != ESP_OK) {
        return csd_err;
    }
    *read_only = SD_CSD_PERM_WRITE_PROTECT(csd) || SD_CSD_TMP_WRITE_PROTECT(csd);
    return card_status();
}

static DSTATUS disk_state(BYTE drive)
{
    if (drive != volume.drive || !link_healthy()) {
        return STA_NOINIT;
    }
    return !volume.snapshot.read_only && app_workers_job_is_current(volume.write_job) ? 0 : STA_PROTECT;
}

static DRESULT read_blocks(BYTE drive, BYTE *buffer, DWORD sector, UINT count)
{
    if (drive != volume.drive || volume.io_failed) {
        return RES_NOTRDY;
    }
    if (sdmmc_read_sectors(&volume.card, buffer, sector, count) != ESP_OK) {
        volume.io_failed = true;
        return RES_ERROR;
    }
    record_health(volume.snapshot.attachment);
    return RES_OK;
}

static DRESULT write_blocks(BYTE drive, const BYTE *buffer, DWORD sector, UINT count)
{
    if (drive != volume.drive || volume.io_failed) {
        return RES_NOTRDY;
    }
    if (volume.snapshot.read_only) return RES_WRPRT;
    if (!app_workers_job_is_current(volume.write_job)) {
        // A stale write may have left dirty FatFs state. Do not let another
        // job flush it later, even if the same physical card is still present.
        volume.io_failed = true;
        record_health(0);
        return RES_WRPRT;
    }
    // Never initialize or reselect a different card to recover a failed write.
    if (!link_healthy()) return RES_NOTRDY;
    if (!app_workers_job_is_current(volume.write_job)) {
        volume.io_failed = true;
        record_health(0);
        return RES_NOTRDY;
    }
    if (sdmmc_write_sectors(&volume.card, buffer, sector, count) != ESP_OK) {
        volume.io_failed = true;
        return RES_ERROR;
    }
    record_health(volume.snapshot.attachment);
    return RES_OK;
}

static DRESULT disk_control(BYTE drive, BYTE cmd, void *buffer)
{
    if (drive != volume.drive || volume.io_failed) {
        return RES_NOTRDY;
    }
    switch (cmd) {
    case CTRL_SYNC:
        // SDMMC writes are synchronous. Recheck the link before reporting completion.
        return link_healthy() ? RES_OK : RES_NOTRDY;
    case GET_SECTOR_COUNT:
        *(DWORD *)buffer = volume.card.csd.capacity;
        return RES_OK;
    case GET_SECTOR_SIZE:
        *(WORD *)buffer = volume.card.csd.sector_size;
        return RES_OK;
    default:
        return RES_PARERR;
    }
}

static void close_volume(void)
{
    record_health(0);
    if (volume.drive != FF_DRV_NOT_USED) {
        f_mount(NULL, volume.root, 0);
        ff_diskio_unregister(volume.drive);
    }
    if (volume.host_up) {
        sdmmc_host_deinit();
    }
    memset(&volume, 0, sizeof(volume));
    volume.drive = FF_DRV_NOT_USED;
}

vault_repo_result_t sd_vault_guard(const storage_vault_binding_t *binding, bool write)
{
    if (!binding || !binding->attachment || binding->attachment != volume.snapshot.attachment ||
        !app_workers_job_is_current(binding->job) || volume.snapshot.state != STORAGE_SD_READY ||
        !link_healthy()) return VAULT_REPO_CANCELLED;
    if (write && volume.snapshot.read_only) return VAULT_REPO_READ_ONLY;
    if (write && volume.write_job != binding->job) return VAULT_REPO_CANCELLED;
    return app_workers_job_is_current(binding->job) ? VAULT_REPO_OK : VAULT_REPO_CANCELLED;
}

vault_repo_result_t storage_vault_begin(storage_vault_binding_t *binding,
    const app_work_job_t *job, uint64_t attachment, vault_repository_t *repo)
{
    if (!binding || !job || !repo || volume.write_job ||
        (job->kind != APP_WORK_STORAGE_READ && job->kind != APP_WORK_STORAGE_WRITE &&
         job->kind != APP_WORK_STORAGE_DIAGNOSTIC_READ && job->kind != APP_WORK_STORAGE_DIAGNOSTIC_WRITE))
        return VAULT_REPO_INVALID;
    *binding = (storage_vault_binding_t){.job = job, .attachment = attachment};
    snprintf(binding->directory, sizeof(binding->directory), "%s", volume.root);
    vault_repo_result_t result = sd_vault_guard(binding, false);
    if (result != VAULT_REPO_OK) return result;
    if (job->kind == APP_WORK_STORAGE_WRITE) {
        if (volume.snapshot.error != ESP_OK) return VAULT_REPO_IO;
        char legacy[24];
        FILINFO info;
        snprintf(legacy, sizeof(legacy), "%svault.bak.tmp", volume.root);
        FRESULT found = f_stat(legacy, &info);
        if (found == FR_OK) return VAULT_REPO_CONFLICT;
        if (found != FR_NO_FILE) return VAULT_REPO_IO;
    }
    if (job->kind == APP_WORK_STORAGE_WRITE || job->kind == APP_WORK_STORAGE_DIAGNOSTIC_WRITE) {
        if (volume.snapshot.read_only) return VAULT_REPO_READ_ONLY;
        volume.write_job = job;
    }
    sd_vault_bind(binding, repo);
    return VAULT_REPO_OK;
}

void storage_vault_end(storage_vault_binding_t *binding)
{
    if (binding && binding->job && volume.write_job == binding->job) {
        if (!app_workers_job_is_current(binding->job)) {
            volume.io_failed = true;
            record_health(0);
        }
        volume.write_job = NULL;
        volume.inventory_dirty = true;
    }
    if (binding) memset(binding, 0, sizeof(*binding));
}

static void inspect_filesystem(const app_work_job_t *job)
{
    if (volume.snapshot.state != STORAGE_SD_READY) return;
    volume.snapshot.collection = STORAGE_COLLECTION_UNKNOWN;
    volume.snapshot.error = ESP_OK;
    volume.snapshot.legacy_artifact = false;
    memset(volume.snapshot.artifacts, 0, sizeof(volume.snapshot.artifacts));

    storage_vault_binding_t binding;
    vault_repository_t repo;
    vault_repo_result_t result = storage_vault_begin(&binding, job, volume.snapshot.attachment, &repo);
    if (result == VAULT_REPO_OK) {
        uint8_t *file = heap_caps_malloc(VAULT_MAX_FILE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (file) {
            vault_repo_workspace_t workspace = {.file = file, .file_capacity = VAULT_MAX_FILE};
            vault_repo_inventory_t inventory;
            result = vault_repo_scan(&repo, &workspace, NULL, &inventory);
            if (result == VAULT_REPO_OK) {
                volume.snapshot.collection = STORAGE_COLLECTION_EMPTY;
                for (unsigned i = 0; i < VAULT_FILE_COUNT; i++) {
                    volume.snapshot.artifacts[i] = inventory.files[i].state;
                    if (inventory.files[i].state != VAULT_ARTIFACT_ABSENT)
                        volume.snapshot.collection = STORAGE_COLLECTION_ARTIFACTS;
                }
            }
            free(file);
        } else result = VAULT_REPO_CAPACITY;
        // Recognize a legacy artifact without operating on it.
        char path[24];
        snprintf(path, sizeof(path), "%svault.bak.tmp", volume.root);
        FILINFO info;
        FRESULT legacy = sd_vault_guard(&binding, false) == VAULT_REPO_OK ? f_stat(path, &info) : FR_NOT_READY;
        if (legacy == FR_OK) {
            volume.snapshot.legacy_artifact = true;
            if (result == VAULT_REPO_OK) volume.snapshot.collection = STORAGE_COLLECTION_ARTIFACTS;
        } else if (legacy != FR_NO_FILE) result = VAULT_REPO_IO;
        storage_vault_end(&binding);
    }
    if (result != VAULT_REPO_OK) volume.snapshot.error = ESP_FAIL;
    else volume.inventory_dirty = false;

    FATFS *fs;
    DWORD free_clusters;
    if (f_getfree(volume.root, &free_clusters, &fs) == FR_OK) {
        const uint64_t cluster_size = (uint64_t)fs->csize * volume.card.csd.sector_size;
        volume.snapshot.total_bytes = (fs->n_fatent - 2) * cluster_size;
        volume.snapshot.free_bytes = free_clusters * cluster_size;
    } else {
        volume.snapshot.total_bytes = 0;
        volume.snapshot.free_bytes = 0;
        volume.snapshot.error = ESP_FAIL;
    }
}

static void open_volume(const app_work_job_t *job)
{
    const sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    const sdmmc_slot_config_t slot = board_sd_slot();
    esp_err_t err = sdmmc_host_init();
    if (err == ESP_OK) {
        volume.host_up = true;
        err = sdmmc_host_init_slot(host.slot, &slot);
    }
    if (err != ESP_OK) {
        close_volume();
        volume.snapshot = snapshot_for(STORAGE_SD_PROBE_FAILED, err);
        return;
    }

    // Host setup is separate from filesystem mount, so an unformatted card
    // can still be monitored and reported as physically responsive.
    err = sdmmc_card_init(&host, &volume.card);
    if (err != ESP_OK) {
        close_volume();
        const storage_sd_state_t state = (err == ESP_ERR_TIMEOUT || err == ESP_ERR_NOT_FOUND) ?
                                         STORAGE_SD_NO_RESPONSE : STORAGE_SD_PROBE_FAILED;
        volume.snapshot = snapshot_for(state, err);
        return;
    }

    volume.snapshot = snapshot_for(STORAGE_SD_UNSUPPORTED, ESP_ERR_NOT_SUPPORTED);
    volume.snapshot.attachment = ++next_attachment;
    if (!volume.card.is_mem || volume.card.is_mmc) {
        return;
    }
    err = read_protection(&volume.snapshot.read_only);
    if (err != ESP_OK) {
        close_volume();
        volume.snapshot = snapshot_for(STORAGE_SD_PROBE_FAILED, err);
        return;
    }
    err = ff_diskio_get_drive(&volume.drive);
    if (err != ESP_OK) {
        volume.snapshot.state = STORAGE_SD_MOUNT_FAILED;
        volume.snapshot.error = err;
        return;
    }

    static const ff_diskio_impl_t operations = {
        .init = disk_state,
        .status = disk_state,
        .read = read_blocks,
        .write = write_blocks,
        .ioctl = disk_control,
    };
    volume.root[0] = (char)('0' + volume.drive);
    volume.root[1] = ':';
    volume.root[2] = '/';
    ff_diskio_register(volume.drive, &operations);
    if (f_mount(&volume.fs, volume.root, 1) != FR_OK) {
        volume.snapshot.state = STORAGE_SD_MOUNT_FAILED;
        volume.snapshot.error = ESP_FAIL;
        return;
    }
    if (volume.fs.fs_type == FS_FAT32) {
        volume.snapshot.state = STORAGE_SD_READY;
        inspect_filesystem(job);
    }
}

static void test_write(const app_work_job_t *job, uint64_t attachment)
{
    storage_sd_snapshot_t *snapshot = &volume.snapshot;
    snapshot->write = ESP_ERR_INVALID_STATE;
    snapshot->read = ESP_ERR_NOT_FINISHED;
    snapshot->cleanup = ESP_ERR_NOT_FINISHED;
    if (attachment == 0 || snapshot->attachment != attachment ||
        snapshot->state != STORAGE_SD_READY || snapshot->error != ESP_OK ||
        !app_workers_job_is_current(job) || !link_healthy()) {
        return;
    }
    if (snapshot->read_only) {
        snapshot->write = ESP_ERR_NOT_ALLOWED;
        return;
    }
    if (snapshot->free_bytes == 0) {
        snapshot->write = ESP_ERR_NO_MEM;
        return;
    }

    // FIL contains a sector buffer of up to 4 KiB. Keep it off the worker
    // stack while FatFs and SDMMC call into the driver.
    FIL *file = heap_caps_malloc(sizeof(*file), MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    if (!file) {
        snapshot->write = ESP_FAIL;
        return;
    }
    volume.write_job = job;
    char path[24];
    FRESULT opened = FR_EXIST;
    for (unsigned i = 0; i < 100 && opened == FR_EXIST; i++) {
        snprintf(path, sizeof(path), "%sDIAG%02u.TMP", volume.root, i);
        opened = f_open(file, path, FA_WRITE | FA_CREATE_NEW);
    }
    if (opened != FR_OK) {
        snapshot->write = opened == FR_WRITE_PROTECTED ? ESP_ERR_NOT_ALLOWED : ESP_FAIL;
        volume.write_job = NULL;
        free(file);
        return;
    }

    uint8_t pattern[512];
    uint8_t observed[sizeof(pattern)];
    for (size_t i = 0; i < sizeof(pattern); i++) {
        pattern[i] = (uint8_t)(i ^ (i >> 8) ^ 0x5a);
    }
    UINT count;
    const FRESULT write_result = f_write(file, pattern, sizeof(pattern), &count);
    bool written = write_result == FR_OK && count == sizeof(pattern) && f_sync(file) == FR_OK;
    written = f_close(file) == FR_OK && written;
    snapshot->write = written ? ESP_OK : ESP_FAIL;
    if (written && app_workers_job_is_current(job)) {
        snapshot->read = ESP_FAIL;
        if (f_open(file, path, FA_READ) == FR_OK) {
            bool verified = f_size(file) == sizeof(pattern) &&
                            f_read(file, observed, sizeof(observed), &count) == FR_OK &&
                            count == sizeof(observed) && memcmp(pattern, observed, count) == 0;
            if (f_close(file) == FR_OK && verified) {
                snapshot->read = ESP_OK;
            }
        }
    }
    snapshot->cleanup = f_unlink(path) == FR_OK ? ESP_OK : ESP_FAIL;
    volume.write_job = NULL;
    free(file);
    if (!volume.io_failed && app_workers_job_is_current(job)) {
        inspect_filesystem(job);
    }
}

static void test_vault_transactions(const app_work_job_t *job, uint64_t attachment)
{
    volume.snapshot.vault_test_done = true;
    storage_vault_binding_t binding;
    vault_repository_t repo;
    vault_repo_result_t result = storage_vault_begin(&binding, job, attachment, &repo);
    if (result != VAULT_REPO_OK) {
        volume.snapshot.vault_test = result;
        return;
    }
    // Use an exclusively created test directory. Never open a pre-existing
    // test directory or any root-level vault artifact for mutation.
    char directory[24];
    FRESULT created = FR_EXIST;
    for (unsigned i = 0; i < 100 && created == FR_EXIST; i++) {
        result = sd_vault_guard(&binding, true);
        if (result != VAULT_REPO_OK) break;
        snprintf(directory, sizeof(directory), "%sVTEST%02u", volume.root, i);
        created = f_mkdir(directory);
    }
    if (result == VAULT_REPO_OK && created == FR_OK) {
        snprintf(binding.directory, sizeof(binding.directory), "%.*s/", (int)sizeof(binding.directory) - 2, directory);
        result = sd_vault_test(&repo);
        // Clean only files within the directory created by this request.
        for (unsigned i = 0; i < VAULT_FILE_COUNT && result == VAULT_REPO_OK; i++) {
            vault_repo_result_t erased = repo.remove(repo.context, (vault_file_t)i);
            if (result == VAULT_REPO_OK && erased != VAULT_REPO_OK && erased != VAULT_REPO_MISSING)
                result = erased;
        }
        if (result == VAULT_REPO_OK) {
            result = sd_vault_guard(&binding, true);
            if (result == VAULT_REPO_OK && f_unlink(directory) != FR_OK) result = VAULT_REPO_IO;
        }
    } else if (result == VAULT_REPO_OK) {
        result = created == FR_EXIST ? VAULT_REPO_CONFLICT : VAULT_REPO_IO;
    }
    storage_vault_end(&binding);
    volume.snapshot.vault_test = result;
    if (!volume.io_failed && app_workers_job_is_current(job)) inspect_filesystem(job);
}

static void publish(sd_volume_result_t *result, app_work_result_t *out)
{
    if (volume.snapshot.attachment != 0) {
        if (link_healthy()) {
            result->checked_at_ms = (uint64_t)esp_timer_get_time() / 1000;
        } else {
            close_volume();
            volume.snapshot = snapshot_for(STORAGE_SD_REMOVED, ESP_ERR_NOT_FOUND);
        }
    }
    result->snapshot = volume.snapshot;
    memcpy(out->bytes, result, sizeof(*result));
    out->size = sizeof(*result);
}

void sd_volume_service(const app_work_job_t *job, app_work_result_t *out)
{
    if (job->size != sizeof(sd_volume_request_t) || !app_workers_job_is_current(job)) {
        return;
    }
    sd_volume_request_t request;
    memcpy(&request, job->bytes, sizeof(request));

    if (job->kind == APP_WORK_STORAGE_DIAGNOSTIC_WRITE) {
        if (request.vault_test) test_vault_transactions(job, request.attachment);
        else test_write(job, request.attachment);
    } else {
        if (request.reinitialize) {
            close_volume();
        }
        if (!volume.host_up) {
            open_volume(job);
        } else if ((request.refresh || volume.inventory_dirty) && link_healthy()) {
            inspect_filesystem(job);
        }
    }
    sd_volume_result_t result = {0};
    publish(&result, out);
}

void sd_volume_classify(const app_work_job_t *job, app_work_result_t *out)
{
    if (job->size != sizeof(uint64_t) || !app_workers_job_is_current(job)) {
        return;
    }
    uint64_t attachment;
    memcpy(&attachment, job->bytes, sizeof(attachment));
    if (attachment == 0 || attachment != volume.snapshot.attachment) {
        return;
    }
    // Reinspect at explicit mount/retry. Only structural data and the public
    // device lookup are used before the user supplies a PIN.
    inspect_filesystem(job);
    sd_volume_result_t result = {.classification_ok = true};
    if (volume.snapshot.state == STORAGE_SD_READY && volume.snapshot.error == ESP_OK &&
        volume.snapshot.artifacts[VAULT_FILE_CURRENT] == VAULT_ARTIFACT_UNVERIFIED &&
        volume.snapshot.artifacts[VAULT_FILE_TEMP] == VAULT_ARTIFACT_ABSENT &&
        !volume.snapshot.legacy_artifact) {
        storage_vault_binding_t binding;
        vault_repository_t repo;
        vault_repo_result_t status = storage_vault_begin(&binding, job, attachment, &repo);
        result.classification_ok = false;
        if (status == VAULT_REPO_OK) {
            uint8_t *file = heap_caps_malloc(VAULT_MAX_FILE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (file) {
                size_t length;
                vault_info_t info;
                vault_esp_identity_t identity;
                if (repo.read(repo.context, VAULT_FILE_CURRENT, file, VAULT_MAX_FILE, &length) == VAULT_REPO_OK &&
                    vault_esp_identity(&identity)) {
                    vault_result_t matched = vault_device_slot(file, length, identity.id, &info);
                    if (matched == VAULT_OK || matched == VAULT_NO_SLOT) {
                        result.device_registered = matched == VAULT_OK;
                        result.classification_ok = !result.device_registered ||
                            pin_retry_wait(info.id, &result.retry_delay_ms);
                    }
                }
                free(file);
            }
            storage_vault_end(&binding);
        }
    }
    publish(&result, out);
}
