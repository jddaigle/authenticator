#include "sd_volume.h"

#include <stdio.h>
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
    const app_work_job_t *write_job;
    storage_sd_snapshot_t snapshot;
} volume = {.drive = FF_DRV_NOT_USED};

static uint64_t next_attachment;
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
        return false;
    }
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
    return RES_OK;
}

static DRESULT write_blocks(BYTE drive, const BYTE *buffer, DWORD sector, UINT count)
{
    if (drive != volume.drive || volume.io_failed) {
        return RES_NOTRDY;
    }
    if (volume.snapshot.read_only || !app_workers_job_is_current(volume.write_job)) {
        return RES_WRPRT;
    }
    // Never initialize or reselect a different card to recover a failed write.
    if (!link_healthy() || !app_workers_job_is_current(volume.write_job)) {
        return RES_NOTRDY;
    }
    if (sdmmc_write_sectors(&volume.card, buffer, sector, count) != ESP_OK) {
        volume.io_failed = true;
        return RES_ERROR;
    }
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

static void inspect_filesystem(void)
{
    if (volume.snapshot.state != STORAGE_SD_READY) {
        return;
    }

    static const char *const artifact_names[] = {"vault.dat", "vault.bak", "vault.tmp", "vault.bak.tmp"};
    volume.snapshot.collection = STORAGE_COLLECTION_EMPTY;
    volume.snapshot.error = ESP_OK;
    for (size_t i = 0; i < sizeof(artifact_names) / sizeof(artifact_names[0]); i++) {
        char path[24];
        snprintf(path, sizeof(path), "%s%s", volume.root, artifact_names[i]);
        FILINFO info;
        FRESULT result = f_stat(path, &info);
        if (result == FR_OK) {
            volume.snapshot.collection = STORAGE_COLLECTION_ARTIFACTS;
            break;
        }
        if (result != FR_NO_FILE) {
            volume.snapshot.collection = STORAGE_COLLECTION_UNKNOWN;
            volume.snapshot.error = ESP_FAIL;
            break;
        }
    }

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

static void open_volume(void)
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
        inspect_filesystem();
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

    volume.write_job = job;
    char path[24];
    FIL file;
    FRESULT opened = FR_EXIST;
    for (unsigned i = 0; i < 100 && opened == FR_EXIST; i++) {
        snprintf(path, sizeof(path), "%sDIAG%02u.TMP", volume.root, i);
        opened = f_open(&file, path, FA_WRITE | FA_CREATE_NEW);
    }
    if (opened != FR_OK) {
        snapshot->write = opened == FR_WRITE_PROTECTED ? ESP_ERR_NOT_ALLOWED : ESP_FAIL;
        volume.write_job = NULL;
        return;
    }

    uint8_t pattern[512];
    uint8_t observed[sizeof(pattern)];
    for (size_t i = 0; i < sizeof(pattern); i++) {
        pattern[i] = (uint8_t)(i ^ (i >> 8) ^ 0x5a);
    }
    UINT count;
    const FRESULT write_result = f_write(&file, pattern, sizeof(pattern), &count);
    bool written = write_result == FR_OK && count == sizeof(pattern) && f_sync(&file) == FR_OK;
    written = f_close(&file) == FR_OK && written;
    snapshot->write = written ? ESP_OK : ESP_FAIL;
    if (written && app_workers_job_is_current(job)) {
        snapshot->read = ESP_FAIL;
        if (f_open(&file, path, FA_READ) == FR_OK) {
            bool verified = f_size(&file) == sizeof(pattern) &&
                            f_read(&file, observed, sizeof(observed), &count) == FR_OK &&
                            count == sizeof(observed) && memcmp(pattern, observed, count) == 0;
            if (f_close(&file) == FR_OK && verified) {
                snapshot->read = ESP_OK;
            }
        }
    }
    snapshot->cleanup = f_unlink(path) == FR_OK ? ESP_OK : ESP_FAIL;
    volume.write_job = NULL;
    if (!volume.io_failed && app_workers_job_is_current(job)) {
        inspect_filesystem();
    }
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
        test_write(job, request.attachment);
    } else {
        if (request.reinitialize) {
            close_volume();
        }
        if (!volume.host_up) {
            open_volume();
        } else if (request.refresh && link_healthy()) {
            inspect_filesystem();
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
    sd_volume_result_t result = {0};
    publish(&result, out);
}
