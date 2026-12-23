#include "collection.h"
#include "account_model.h"
#include "scanner.h"

#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "pin_retry.h"
#include "storage.h"
#include "storage_vault.h"

enum { PREPARED_CAPACITY = 1024, SETUP_PAYLOAD_CAPACITY = 128 };
typedef enum { TRANSFER_NONE, TRANSFER_LOGIN, TRANSFER_RECOVERY_SOURCE, TRANSFER_PREPARED, TRANSFER_EDIT, TRANSFER_RECORDS, TRANSFER_SCAN_DRAFT } transfer_kind_t;
typedef struct {
    uint8_t *data;
    size_t length;
    transfer_kind_t kind;
    uint64_t card_epoch;
    uint64_t session_epoch;
} transfer_t;

typedef struct {
    uint64_t attachment;
    uint8_t pin[VAULT_PIN_BYTES];
    char name[TOTP_FIELD_MAX + 1];
} prepare_request_t;

typedef struct {
    uint64_t attachment;
    uint8_t pin[VAULT_PIN_BYTES];
    collection_result_t status;
    bool recovery;
    collection_recovery_credential_t credential;
} login_request_t;

typedef struct {
    uint8_t pin[VAULT_PIN_BYTES];
    uint8_t dek[VAULT_KEY_BYTES];
} recover_pin_request_t;

typedef struct {
    uint64_t attachment;
    uint8_t dek[VAULT_KEY_BYTES];
    uint8_t previous_mac[VAULT_MANIFEST_BYTES];
    bool recovery;
} save_request_t;

typedef struct {
    collection_result_t status;
    uint64_t delay;
    uint8_t dek[VAULT_KEY_BYTES];
    union {
        uint8_t recovery[VAULT_KEY_BYTES];
        uint8_t previous_mac[VAULT_MANIFEST_BYTES];
    };
    uint8_t id[VAULT_ID_BYTES];
} reply_t;

_Static_assert(sizeof(prepare_request_t) <= APP_WORK_BYTES, "Setup request exceeds mailbox");
_Static_assert(sizeof(login_request_t) <= APP_WORK_BYTES, "Login request exceeds mailbox");
_Static_assert(sizeof(save_request_t) <= APP_WORK_BYTES, "Save request exceeds mailbox");
_Static_assert(sizeof(reply_t) <= APP_WORK_BYTES, "Collection reply exceeds mailbox");

static vault_esp_identity_t identity;
static SemaphoreHandle_t transfer_mutex;
static transfer_t transfer;
static bool retry_ready;
static bool read_pending;
static bool recover_pin_pending;
static uint8_t recovery_previous_mac[VAULT_MANIFEST_BYTES];
static uint8_t session_dek[VAULT_KEY_BYTES];
static uint8_t recovery_key[VAULT_KEY_BYTES];
static uint8_t recovery_id[VAULT_ID_BYTES];
static collection_records_t *records;
static totp_account_t draft;
static size_t draft_index = SIZE_MAX;
static size_t duplicate_scan_index = SIZE_MAX;
static bool draft_valid;
static collection_result_t last_result;
static uint64_t observed_card_epoch;

typedef enum { WAIT_NONE, WAIT_LOGIN, WAIT_PREPARE, WAIT_ACKNOWLEDGE, WAIT_SAVE, WAIT_DELETE,
               WAIT_RECOVER_READ, WAIT_RECOVER_PIN, WAIT_RECOVER_SAVE } waiting_action_t;
static struct {
    waiting_action_t action;
    app_epoch_t epoch;
    app_state_t state;
    uint64_t attachment;
    size_t index;
    uint8_t credential[sizeof(collection_recovery_credential_t)];
    char name[TOTP_FIELD_MAX + 1];
} waiting;

static bool kdf_busy(void)
{
    return app_workers_pending(APP_WORK_KDF) || app_workers_pending(APP_WORK_KDF_DIAGNOSTIC);
}

static bool wait_for_worker(waiting_action_t action, uint64_t attachment, size_t index,
                            const void *credential, const char *name)
{
    if (waiting.action != WAIT_NONE) return false;
    const app_session_t *session = app_controller_session();
    waiting.action = action;
    waiting.epoch = session->epoch;
    waiting.state = session->state;
    waiting.attachment = attachment;
    waiting.index = index;
    if (credential) {
        size_t size = action == WAIT_RECOVER_READ ? sizeof(collection_recovery_credential_t) : VAULT_PIN_BYTES;
        memcpy(waiting.credential, credential, size);
    }
    if (name) memcpy(waiting.name, name, strlen(name) + 1);
    last_result = COLLECTION_RESULT_NONE;
    return true;
}

static void release_data(uint8_t *data, size_t length)
{
    if (data) {
        vault_crypto_clear(data, length);
        free(data);
    }
}

static void clear_transfer(void)
{
    if (!transfer_mutex) return;
    xSemaphoreTake(transfer_mutex, portMAX_DELAY);
    transfer_t old = transfer;
    transfer = (transfer_t){0};
    xSemaphoreGive(transfer_mutex);
    release_data(old.data, old.length);
}

static void clear_scan_transfer(void)
{
    if (!transfer_mutex) return;
    xSemaphoreTake(transfer_mutex, portMAX_DELAY);
    transfer_t old = {0};
    if (transfer.kind == TRANSFER_SCAN_DRAFT) {
        old = transfer;
        transfer = (transfer_t){0};
    }
    xSemaphoreGive(transfer_mutex);
    release_data(old.data, old.length);
}

static bool put_transfer(const app_work_job_t *job, transfer_kind_t kind, uint8_t *data, size_t length)
{
    xSemaphoreTake(transfer_mutex, portMAX_DELAY);
    bool ok = !transfer.data && app_workers_job_is_current(job);
    if (ok) transfer = (transfer_t){data, length, kind, job->card_epoch, job->session_epoch};
    xSemaphoreGive(transfer_mutex);
    return ok;
}

static transfer_t take_transfer(const app_work_job_t *job, transfer_kind_t kind)
{
    transfer_t owned = {0};
    xSemaphoreTake(transfer_mutex, portMAX_DELAY);
    if (transfer.kind == kind && transfer.card_epoch == job->card_epoch &&
        transfer.session_epoch == job->session_epoch && app_workers_job_is_current(job)) {
        owned = transfer;
        transfer = (transfer_t){0};
    }
    xSemaphoreGive(transfer_mutex);
    return owned;
}

static bool publish_records(const app_work_job_t *job, collection_records_t *next)
{
    return next && put_transfer(job, TRANSFER_RECORDS, (uint8_t *)next, collection_records_size(next->count));
}

static collection_records_t *take_records(const app_work_result_t *work)
{
    collection_records_t *next = NULL;
    xSemaphoreTake(transfer_mutex, portMAX_DELAY);
    if (transfer.kind == TRANSFER_RECORDS && transfer.card_epoch == work->card_epoch &&
        transfer.session_epoch == work->session_epoch) {
        next = (collection_records_t *)transfer.data;
        transfer = (transfer_t){0};
    }
    xSemaphoreGive(transfer_mutex);
    return next;
}

static bool take_scan_draft(const app_work_result_t *work, totp_account_t *out)
{
    bool ok = false;
    xSemaphoreTake(transfer_mutex, portMAX_DELAY);
    if (transfer.kind == TRANSFER_SCAN_DRAFT && transfer.length == sizeof(*out) &&
        transfer.card_epoch == work->card_epoch && transfer.session_epoch == work->session_epoch) {
        memcpy(out, transfer.data, sizeof(*out));
        release_data(transfer.data, transfer.length);
        transfer = (transfer_t){0};
        ok = true;
    }
    xSemaphoreGive(transfer_mutex);
    return ok;
}

static bool put_edit(collection_records_t *next)
{
    app_epoch_t epoch = app_controller_session()->epoch;
    xSemaphoreTake(transfer_mutex, portMAX_DELAY);
    bool ok = !transfer.data;
    if (ok) transfer = (transfer_t){
        .data = (uint8_t *)next, .length = collection_records_size(next->count),
        .kind = TRANSFER_EDIT, .card_epoch = epoch.card, .session_epoch = epoch.session,
    };
    xSemaphoreGive(transfer_mutex);
    return ok;
}

bool collection_init(void)
{
    transfer_mutex = xSemaphoreCreateMutex();
    scanner_init();
    retry_ready = pin_retry_init();
    vault_esp_identity(&identity);
    return transfer_mutex != NULL;
}

void collection_cleanup(app_effects_t effects, void *context)
{
    (void)context;
    if (effects & (APP_EFFECT_CLEAR_INPUT | APP_EFFECT_CLEAR_SESSION)) {
        vault_crypto_clear(&waiting, sizeof(waiting));
        scanner_clear_preview();
        clear_scan_transfer();
        totp_account_clear(&draft);
        draft_valid = false;
        draft_index = SIZE_MAX;
        duplicate_scan_index = SIZE_MAX;
    }
    if (effects & APP_EFFECT_CLEAR_SESSION) {
        read_pending = false;
        recover_pin_pending = false;
        vault_crypto_clear(recovery_previous_mac, sizeof(recovery_previous_mac));
        clear_transfer();
        vault_crypto_clear(session_dek, sizeof(session_dek));
        vault_crypto_clear(recovery_key, sizeof(recovery_key));
        vault_crypto_clear(recovery_id, sizeof(recovery_id));
        collection_records_free(records);
        records = NULL;
    }
}

bool collection_root_available(void) { return identity.available; }
bool collection_retry_available(void) { return retry_ready; }
bool collection_test_mode(void) { return identity.test_mode; }
bool collection_read_pending(void) { return read_pending; }
bool collection_waiting(void) { return waiting.action != WAIT_NONE || recover_pin_pending; }
collection_result_t collection_last_result(void) { return last_result; }
unsigned collection_account_count(void)
{
    return app_controller_session()->authenticated && records ? (unsigned)records->count : 0;
}

static bool records_available(void)
{
    const app_session_t *session = app_controller_session();
    return records && session->authenticated && session->media == APP_MEDIA_REGISTERED;
}

bool collection_name(char out[TOTP_FIELD_MAX + 1])
{
    if (!out) return false;
    vault_crypto_clear(out, TOTP_FIELD_MAX + 1);
    if (!records_available()) return false;
    memcpy(out, records->name, sizeof(records->name));
    return true;
}

static void public_view(const totp_account_t *account, collection_account_view_t *view)
{
    memcpy(view->issuer, account->issuer, sizeof(view->issuer));
    memcpy(view->account, account->account, sizeof(view->account));
    view->algorithm = account->algorithm;
    view->digits = account->digits;
    view->period = account->period;
}

bool collection_account_view(size_t index, collection_account_view_t *view)
{
    if (!view) return false;
    vault_crypto_clear(view, sizeof(*view));
    if (!records_available() || index >= records->count) return false;
    public_view(&records->items[index].account, view);
    return true;
}

bool collection_duplicate_scan_view(collection_account_view_t *view)
{
    return app_controller_session()->state == APP_STATE_MANUAL_ACCOUNT &&
        last_result == COLLECTION_RESULT_DUPLICATE && collection_account_view(duplicate_scan_index, view);
}

bool collection_draft_view(collection_account_view_t *view)
{
    if (!view) return false;
    vault_crypto_clear(view, sizeof(*view));
    if (!records_available() || !draft_valid) return false;
    public_view(&draft, view);
    return true;
}

totp_result_t collection_account_code(size_t index, int64_t utc, totp_cache_t *cache, totp_display_t *display)
{
    if (!records_available() || index >= records->count) {
        totp_cache_clear(cache);
        totp_display_clear(display);
        return TOTP_ACCESS_DENIED;
    }
    const app_session_t *session = app_controller_session();
    return totp_refresh(session, session->epoch, &records->items[index].account,
                        records->generation, utc, cache, display);
}

static collection_result_t storage_result(vault_repo_result_t result)
{
    switch (result) {
    case VAULT_REPO_OK: return COLLECTION_RESULT_OK;
    case VAULT_REPO_FULL: return COLLECTION_RESULT_FULL;
    case VAULT_REPO_READ_ONLY: return COLLECTION_RESULT_READ_ONLY;
    case VAULT_REPO_CAPACITY: return COLLECTION_RESULT_CAPACITY;
    case VAULT_REPO_INVALID: return COLLECTION_RESULT_CORRUPT;
    default: return COLLECTION_RESULT_STORAGE;
    }
}

static void send_reply(app_work_result_t *out, reply_t *reply)
{
    memcpy(out->bytes, reply, sizeof(*reply));
    out->size = sizeof(*reply);
    vault_crypto_clear(reply, sizeof(*reply));
}

static vault_access_t device_access(const uint8_t *pin, vault_esp_identity_t *root)
{
    vault_access_t access = {.type = VAULT_DEVICE, .secret = pin,
        .iterations = VAULT_PIN_ITERATIONS_TEST, .root = vault_esp_identity_hmac, .root_context = root};
    memcpy(access.device_id, root->id, sizeof(access.device_id));
    return access;
}

static void prepare_worker(const app_work_job_t *job, app_work_result_t *out)
{
    reply_t reply = {.status = COLLECTION_RESULT_STORAGE};
    if (job->size != sizeof(prepare_request_t)) {
        send_reply(out, &reply);
        return;
    }
    prepare_request_t request;
    memcpy(&request, job->bytes, sizeof(request));
    uint8_t *candidate = malloc(PREPARED_CAPACITY);
    uint8_t payload[SETUP_PAYLOAD_CAPACITY], scratch[SETUP_PAYLOAD_CAPACITY];
    size_t payload_length, length = 0;
    vault_info_t info;
    vault_esp_identity_t root = identity;
    vault_access_t device = device_access(request.pin, &root);
    vault_access_t recovery = {.type = VAULT_RECOVERY, .secret = reply.recovery};
    if (!root.available) reply.status = COLLECTION_RESULT_ROOT;
    else if (candidate && app_workers_job_is_current(job) &&
        vault_payload_encode(request.name, NULL, 0, payload, sizeof(payload), &payload_length) == VAULT_OK &&
        vault_random(vault_esp_random, NULL, reply.recovery, sizeof(reply.recovery)) == VAULT_CRYPTO_OK &&
        vault_create(vault_esp_random, NULL, &device, &recovery, payload, payload_length,
                     candidate, PREPARED_CAPACITY, &length) == VAULT_OK &&
        vault_open(candidate, length, &recovery, reply.dek, scratch, sizeof(scratch), &info) == VAULT_OK &&
        put_transfer(job, TRANSFER_PREPARED, candidate, length)) {
        memcpy(reply.id, info.id, sizeof(reply.id));
        candidate = NULL;
        reply.status = COLLECTION_RESULT_OK;
    }
    release_data(candidate, PREPARED_CAPACITY);
    vault_crypto_clear(payload, sizeof(payload));
    vault_crypto_clear(scratch, sizeof(scratch));
    vault_crypto_clear(&request, sizeof(request));
    if (reply.status != COLLECTION_RESULT_OK) {
        vault_crypto_clear(reply.dek, sizeof(reply.dek));
        vault_crypto_clear(reply.recovery, sizeof(reply.recovery));
    }
    send_reply(out, &reply);
}

static void read_login_worker(const app_work_job_t *job, app_work_result_t *out)
{
    if (job->size != sizeof(login_request_t)) return;
    login_request_t request;
    memcpy(&request, job->bytes, sizeof(request));
    request.status = COLLECTION_RESULT_STORAGE;
    storage_vault_binding_t binding;
    vault_repository_t repo;
    vault_repo_result_t result = storage_vault_begin(&binding, job, request.attachment, &repo);
    if (result == VAULT_REPO_OK) {
        uint8_t *file = heap_caps_malloc(VAULT_MAX_FILE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (file) {
            size_t length = 0;
            result = repo.read(repo.context, VAULT_FILE_CURRENT, file, VAULT_MAX_FILE, &length);
            request.status = storage_result(result);
            if (result == VAULT_REPO_OK) {
                if (put_transfer(job, TRANSFER_LOGIN, file, length)) file = NULL;
                else request.status = COLLECTION_RESULT_STORAGE;
            }
            release_data(file, result == VAULT_REPO_OK ? length : 0);
        }
        storage_vault_end(&binding);
    } else request.status = storage_result(result);
    memcpy(out->bytes, &request, sizeof(request));
    out->size = sizeof(request);
    vault_crypto_clear(&request, sizeof(request));
}

static void unlock_worker(const app_work_job_t *job, app_work_result_t *out)
{
    reply_t reply = {.status = COLLECTION_RESULT_STORAGE};
    if (job->size != sizeof(login_request_t)) {
        send_reply(out, &reply);
        return;
    }
    login_request_t request;
    memcpy(&request, job->bytes, sizeof(request));
    transfer_t file = take_transfer(job, TRANSFER_LOGIN);
    uint8_t *plain = NULL;
    size_t plain_length = 0;
    if (request.status != COLLECTION_RESULT_OK) {
        reply.status = request.status;
        goto done;
    }
    if (!file.data) goto done;
    vault_esp_identity_t root = identity;
    if (!root.available) {
        reply.status = COLLECTION_RESULT_ROOT;
        goto done;
    }
    vault_info_t info;
    vault_result_t checked = vault_device_slot(file.data, file.length, root.id, &info);
    if (checked != VAULT_OK) {
        reply.status = checked == VAULT_NO_SLOT ? COLLECTION_RESULT_NO_DEVICE : COLLECTION_RESULT_CORRUPT;
        goto done;
    }
    plain_length = info.payload_length;
    plain = heap_caps_malloc(plain_length, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!plain) plain = heap_caps_malloc(plain_length, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!plain || !app_workers_job_is_current(job) || !pin_retry_start_attempt(info.id, &reply.delay)) goto done;
    if (reply.delay) {
        reply.status = COLLECTION_RESULT_RETRY;
        goto done;
    }
    vault_access_t access = device_access(request.pin, &root);
    checked = vault_open(file.data, file.length, &access, reply.dek, plain, plain_length, &info);
    if (!app_workers_job_is_current(job)) goto done;
    if (checked == VAULT_OK) {
        collection_records_t *decoded = collection_records_decode(plain, info.payload_length, &info,
            file.data + file.length - VAULT_MANIFEST_BYTES);
        if (decoded && pin_retry_success(info.id) && publish_records(job, decoded)) {
            decoded = NULL;
            reply.status = COLLECTION_RESULT_OK;
        }
        collection_records_free(decoded);
    } else if (checked == VAULT_AUTH_FAILED) {
        // vault_open clears info on failure, so recover the public lookup ID.
        if (vault_inspect(file.data, file.length, &info) == VAULT_OK && pin_retry_wait(info.id, &reply.delay))
            reply.status = COLLECTION_RESULT_WRONG_PIN;
    } else if (checked == VAULT_INVALID || checked == VAULT_UNSUPPORTED || checked == VAULT_INTEGRITY_FAILED)
        reply.status = COLLECTION_RESULT_CORRUPT;
    else if (checked == VAULT_NO_SLOT)
        reply.status = COLLECTION_RESULT_NO_DEVICE;
    else if (checked == VAULT_CRYPTO_ERROR)
        reply.status = COLLECTION_RESULT_ROOT;
done:
    if (reply.status != COLLECTION_RESULT_OK) vault_crypto_clear(reply.dek, sizeof(reply.dek));
    release_data(plain, plain_length);
    release_data(file.data, file.length);
    vault_crypto_clear(&request, sizeof(request));
    send_reply(out, &reply);
}

static void verify_recovery_worker(const app_work_job_t *job, app_work_result_t *out)
{
    reply_t reply = {.status = COLLECTION_RESULT_STORAGE};
    if (job->size != sizeof(login_request_t)) {
        send_reply(out, &reply);
        return;
    }
    login_request_t request;
    memcpy(&request, job->bytes, sizeof(request));
    transfer_t file = take_transfer(job, TRANSFER_LOGIN);
    uint8_t *plain = NULL;
    size_t plain_length = 0;
    if (request.status != COLLECTION_RESULT_OK) reply.status = request.status;
    else if (file.data) {
        vault_info_t info;
        if (vault_inspect(file.data, file.length, &info) != VAULT_OK || info.slots != 2) {
            reply.status = COLLECTION_RESULT_CORRUPT;
        } else if (request.credential.has_id &&
                   memcmp(request.credential.id, info.id, VAULT_ID_BYTES)) {
            reply.status = COLLECTION_RESULT_RECOVERY_VAULT;
        } else {
            plain_length = info.payload_length;
            plain = malloc(plain_length);
            vault_access_t access = {.type = VAULT_RECOVERY, .secret = request.credential.key};
            if (!plain) reply.status = COLLECTION_RESULT_CAPACITY;
            else {
                vault_result_t result = vault_open(file.data, file.length, &access,
                    reply.dek, plain, plain_length, &info);
                if (result == VAULT_AUTH_FAILED) reply.status = COLLECTION_RESULT_RECOVERY_KEY;
                else if (result != VAULT_OK) reply.status = COLLECTION_RESULT_CORRUPT;
                else if (put_transfer(job, TRANSFER_RECOVERY_SOURCE, file.data, file.length)) {
                    file.data = NULL;
                    reply.status = COLLECTION_RESULT_OK;
                }
            }
        }
    }
    if (reply.status != COLLECTION_RESULT_OK) vault_crypto_clear(reply.dek, sizeof(reply.dek));
    release_data(plain, plain_length);
    release_data(file.data, file.length);
    vault_crypto_clear(&request, sizeof(request));
    send_reply(out, &reply);
}

static void recover_pin_worker(const app_work_job_t *job, app_work_result_t *out)
{
    reply_t reply = {.status = COLLECTION_RESULT_STORAGE};
    if (job->size != sizeof(recover_pin_request_t)) {
        send_reply(out, &reply);
        return;
    }
    recover_pin_request_t request;
    memcpy(&request, job->bytes, sizeof(request));
    transfer_t old = take_transfer(job, TRANSFER_RECOVERY_SOURCE);
    uint8_t *candidate = NULL, *plain = NULL;
    size_t plain_length = 0;
    vault_info_t info;
    if (old.data && vault_inspect(old.data, old.length, &info) == VAULT_OK) {
        plain_length = info.payload_length;
        candidate = malloc(old.length);
        plain = malloc(plain_length);
        if (!candidate || !plain) reply.status = COLLECTION_RESULT_CAPACITY;
        else if (app_workers_job_is_current(job)) {
            vault_esp_identity_t root = identity;
            vault_access_t access = device_access(request.pin, &root);
            size_t length;
            vault_result_t result = vault_replace_device(vault_esp_random, NULL, old.data, old.length,
                request.dek, &access, candidate, old.length, &length);
            if (result == VAULT_OK)
                result = vault_open(candidate, length, &access, reply.dek, plain, plain_length, &info);
            if (result != VAULT_OK) reply.status = result == VAULT_CRYPTO_ERROR ?
                COLLECTION_RESULT_ROOT : COLLECTION_RESULT_CORRUPT;
            else if (put_transfer(job, TRANSFER_PREPARED, candidate, length)) {
                memcpy(reply.previous_mac, old.data + old.length - VAULT_MANIFEST_BYTES,
                       sizeof(reply.previous_mac));
                candidate = NULL;
                reply.status = COLLECTION_RESULT_OK;
            }
        }
    }
    if (reply.status != COLLECTION_RESULT_OK) vault_crypto_clear(reply.dek, sizeof(reply.dek));
    release_data(plain, plain_length);
    release_data(candidate, old.length);
    release_data(old.data, old.length);
    vault_crypto_clear(&request, sizeof(request));
    send_reply(out, &reply);
}

static void save_worker(const app_work_job_t *job, app_work_result_t *out)
{
    reply_t reply = {.status = COLLECTION_RESULT_STORAGE};
    if (job->size != sizeof(save_request_t)) {
        send_reply(out, &reply);
        return;
    }
    save_request_t request;
    memcpy(&request, job->bytes, sizeof(request));
    transfer_t candidate = take_transfer(job, TRANSFER_PREPARED);
    vault_info_t info;
    size_t scratch_capacity = request.recovery ? candidate.length : PREPARED_CAPACITY;
    size_t plain_capacity = 0;
    if (candidate.data && vault_inspect(candidate.data, candidate.length, &info) == VAULT_OK)
        plain_capacity = info.payload_length;
    uint8_t *scratch = scratch_capacity ? malloc(scratch_capacity) : NULL;
    uint8_t *plain = plain_capacity ? malloc(plain_capacity) : NULL;
    if (candidate.data && scratch && plain) {
        storage_vault_binding_t binding;
        vault_repository_t repo;
        vault_repo_result_t result = storage_vault_begin(&binding, job, request.attachment, &repo);
        if (result == VAULT_REPO_OK) {
            collection_records_t *decoded = NULL;
            if (vault_open_dek(candidate.data, candidate.length, request.dek, plain, plain_capacity, &info) == VAULT_OK)
                decoded = collection_records_decode(plain, info.payload_length, &info,
                    candidate.data + candidate.length - VAULT_MANIFEST_BYTES);
            if (decoded) {
                vault_repo_workspace_t workspace = {scratch, scratch_capacity, plain, plain_capacity};
                result = VAULT_REPO_CANCELLED;
                if (app_workers_job_is_current(job) && (!request.recovery || pin_retry_success(info.id)))
                    result = vault_repo_save(&repo, &workspace, request.dek, candidate.data, candidate.length,
                        request.recovery ? request.previous_mac : NULL);
                if (result == VAULT_REPO_OK) {
                    if (publish_records(job, decoded)) decoded = NULL;
                    else result = VAULT_REPO_CANCELLED;
                }
            } else result = VAULT_REPO_CAPACITY;
            collection_records_free(decoded);
            storage_vault_end(&binding);
        }
        reply.status = storage_result(result);
    }
    release_data(scratch, scratch_capacity);
    release_data(candidate.data, candidate.length);
    release_data(plain, plain_capacity);
    vault_crypto_clear(&request, sizeof(request));
    send_reply(out, &reply);
}

static void edit_worker(const app_work_job_t *job, app_work_result_t *out)
{
    reply_t reply = {.status = COLLECTION_RESULT_STORAGE};
    if (job->size != sizeof(save_request_t)) {
        send_reply(out, &reply);
        return;
    }
    save_request_t request;
    memcpy(&request, job->bytes, sizeof(request));
    transfer_t pending = take_transfer(job, TRANSFER_EDIT);
    collection_records_t *next = (collection_records_t *)pending.data;
    uint8_t *old_file = NULL, *candidate = NULL, *plain = NULL;
    size_t plain_capacity = 0, candidate_capacity = 0;
    storage_vault_binding_t binding;
    vault_repository_t repo;
    vault_repo_result_t result = VAULT_REPO_CAPACITY;
    if (!next) goto done;
    result = storage_vault_begin(&binding, job, request.attachment, &repo);
    if (result != VAULT_REPO_OK) goto done;
    old_file = heap_caps_malloc(VAULT_MAX_FILE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (old_file) {
        size_t old_length;
        result = repo.read(repo.context, VAULT_FILE_CURRENT, old_file, VAULT_MAX_FILE, &old_length);
        vault_info_t info;
        if (result == VAULT_REPO_OK) {
            if (vault_inspect(old_file, old_length, &info) != VAULT_OK ||
                !vault_manifest_equal(old_file + old_length - VAULT_MANIFEST_BYTES, next->manifest))
                result = VAULT_REPO_CONFLICT;
        }
        if (result == VAULT_REPO_OK) {
            // Workspace must also fit the previous payload during readback.
            size_t max_payload = 4 + TOTP_FIELD_MAX + next->count * (22 + 2 * TOTP_FIELD_MAX + TOTP_SECRET_MAX);
            plain_capacity = max_payload > info.payload_length ? max_payload : info.payload_length;
            candidate_capacity = VAULT_HEADER_BYTES + VAULT_MAX_SLOTS * VAULT_SLOT_BYTES + 64 + max_payload;
            plain = malloc(plain_capacity);
            candidate = malloc(candidate_capacity);
            result = VAULT_REPO_CAPACITY;
            if (plain && candidate && app_workers_job_is_current(job)) {
                size_t payload_length, candidate_length;
                if (vault_payload_encode(next->name, next->items, next->count, plain, plain_capacity,
                                         &payload_length) == VAULT_OK &&
                    vault_set_payload(vault_esp_random, NULL, old_file, old_length, request.dek, plain,
                                      payload_length, candidate, candidate_capacity, &candidate_length) == VAULT_OK) {
                    vault_repo_workspace_t workspace = {old_file, VAULT_MAX_FILE, plain, plain_capacity};
                    result = vault_repo_save(&repo, &workspace, request.dek, candidate, candidate_length, next->manifest);
                    if (result == VAULT_REPO_OK) {
                        next->generation = info.generation + 1;
                        memcpy(next->manifest, candidate + candidate_length - VAULT_MANIFEST_BYTES,
                               sizeof(next->manifest));
                        if (publish_records(job, next)) next = NULL;
                        else result = VAULT_REPO_CANCELLED;
                    }
                } else result = VAULT_REPO_INVALID;
            }
        }
    } else result = VAULT_REPO_CAPACITY;
    storage_vault_end(&binding);
done:
    reply.status = storage_result(result);
    release_data(old_file, old_file ? VAULT_MAX_FILE : 0);
    release_data(candidate, candidate_capacity);
    release_data(plain, plain_capacity);
    collection_records_free(next);
    vault_crypto_clear(&request, sizeof(request));
    send_reply(out, &reply);
}

static void scan_worker(const app_work_job_t *job, app_work_result_t *out)
{
    reply_t reply = {.status = COLLECTION_RESULT_CAMERA};
    if (job->size == sizeof(bool)) {
        bool qvga;
        memcpy(&qvga, job->bytes, sizeof(qvga));
        totp_account_t *scanned = calloc(1, sizeof(*scanned));
        if (scanned) {
            scanner_result_t result = scanner_run(job, qvga, scanned, sizeof(*scanned), qr_account_parse);
            if (result == SCANNER_FOUND &&
                put_transfer(job, TRANSFER_SCAN_DRAFT, (uint8_t *)scanned, sizeof(*scanned))) {
                scanned = NULL;
                reply.status = COLLECTION_RESULT_OK;
            }
            release_data((uint8_t *)scanned, sizeof(*scanned));
        } else reply.status = COLLECTION_RESULT_CAPACITY;
    }
    send_reply(out, &reply);
}

static void recovery_scan_worker(const app_work_job_t *job, app_work_result_t *out)
{
    collection_recovery_credential_t credential;
    if (scanner_run(job, false, &credential, sizeof(credential), collection_parse_recovery_qr) == SCANNER_FOUND) {
        memcpy(out->bytes, &credential, sizeof(credential));
        out->size = sizeof(credential);
    }
    vault_crypto_clear(&credential, sizeof(credential));
}

static void dispatch_work(app_event_kind_t event, app_effects_t effect,
                          app_work_handler_t handler, const void *input, size_t size)
{
    app_controller_work_t work = {.effect = effect, .handler = handler, .input = input, .input_size = size};
    app_controller_dispatch((app_event_t){.kind = event}, &work);
}

static collection_result_t account_result(account_change_result_t result)
{
    switch (result) {
    case ACCOUNT_CHANGE_OK: return COLLECTION_RESULT_OK;
    case ACCOUNT_CHANGE_DUPLICATE: return COLLECTION_RESULT_DUPLICATE;
    case ACCOUNT_CHANGE_CAPACITY: return COLLECTION_RESULT_CAPACITY;
    default: return COLLECTION_RESULT_INVALID_ACCOUNT;
    }
}

bool collection_account_prepare(size_t index, totp_text_t issuer, totp_text_t account,
    totp_text_t secret, bool replace_secret, totp_algorithm_t algorithm, unsigned digits, unsigned period)
{
    app_state_t state = app_controller_session()->state;
    if (!records_available() || (index == SIZE_MAX && state != APP_STATE_MANUAL_ACCOUNT) ||
        (index != SIZE_MAX && state != APP_STATE_EDIT_ACCOUNT)) return false;
    draft_valid = false;
    account_change_result_t result = collection_account_parse(records, index, issuer, account, secret,
        replace_secret, algorithm, digits, period, &draft);
    last_result = account_result(result);
    if (result != ACCOUNT_CHANGE_OK) return false;
    draft_index = index;
    draft_valid = true;
    app_controller_dispatch((app_event_t){.kind = APP_EVENT_ACCOUNT_MANUAL_ACCEPTED}, NULL);
    return app_controller_session()->state == APP_STATE_CONFIRM_ACCOUNT;
}

static bool save_change(size_t index, bool remove)
{
    if (!records_available()) return false;
    storage_sd_snapshot_t card = storage_sd_snapshot();
    if (card.state != STORAGE_SD_READY || card.error != ESP_OK || !card.attachment || card.read_only) {
        last_result = card.read_only ? COLLECTION_RESULT_READ_ONLY : COLLECTION_RESULT_STORAGE;
        return false;
    }
    if (card.busy) {
        return wait_for_worker(remove ? WAIT_DELETE : WAIT_SAVE, card.attachment, index, NULL, NULL);
    }
    uint8_t id[VAULT_ID_BYTES] = {0};
    if (index == SIZE_MAX && vault_random(vault_esp_random, NULL, id, sizeof(id)) != VAULT_CRYPTO_OK) {
        last_result = COLLECTION_RESULT_ROOT;
        return false;
    }
    collection_records_t *next;
    account_change_result_t changed = collection_records_change(records, index, &draft, id, remove, &next);
    last_result = account_result(changed);
    if (changed != ACCOUNT_CHANGE_OK) return false;
    if (!put_edit(next)) {
        collection_records_free(next);
        last_result = COLLECTION_RESULT_STORAGE;
        return false;
    }
    save_request_t request = {.attachment = card.attachment};
    memcpy(request.dek, session_dek, sizeof(request.dek));
    last_result = COLLECTION_RESULT_NONE;
    dispatch_work(APP_EVENT_ACCOUNT_SAVE_CONFIRMED, APP_EFFECT_SAVE, edit_worker, &request, sizeof(request));
    vault_crypto_clear(&request, sizeof(request));
    if (app_controller_session()->state != APP_STATE_SAVING) {
        clear_transfer();
        return false;
    }
    totp_account_clear(&draft);
    draft_valid = false;
    return true;
}

bool collection_scan_start(bool qvga)
{
    app_state_t state = app_controller_session()->state;
    if (!records_available() || (state != APP_STATE_UNLOCKED && state != APP_STATE_CLOCK_INVALID &&
        state != APP_STATE_MANUAL_ACCOUNT)) return false;
    if (records->count >= VAULT_MAX_ACCOUNTS) {
        last_result = COLLECTION_RESULT_CAPACITY;
        return false;
    }
    if (app_workers_pending(APP_WORK_CAMERA)) {
        last_result = COLLECTION_RESULT_BUSY;
        return false;
    }
    last_result = COLLECTION_RESULT_NONE;
    dispatch_work(APP_EVENT_START_ACCOUNT_SCAN, APP_EFFECT_SCAN_ACCOUNT, scan_worker, &qvga, sizeof(qvga));
    return app_controller_session()->state == APP_STATE_SCAN_ACCOUNT;
}

bool collection_account_save(void)
{
    return app_controller_session()->state == APP_STATE_CONFIRM_ACCOUNT && draft_valid &&
           save_change(draft_index, false);
}

bool collection_account_delete(size_t index)
{
    return app_controller_session()->state == APP_STATE_CONFIRM_DELETE && save_change(index, true);
}

bool collection_prepare(const uint8_t pin[VAULT_PIN_BYTES], const char *name)
{
    if (!collection_root_available() || !collection_retry_available()) {
        last_result = collection_root_available() ? COLLECTION_RESULT_STORAGE : COLLECTION_RESULT_ROOT;
        return false;
    }
    if (app_controller_session()->state != APP_STATE_CONFIRM_PIN || !pin || !name) return false;
    storage_sd_snapshot_t card = storage_sd_snapshot();
    if (card.state != STORAGE_SD_READY || card.error != ESP_OK ||
        card.collection != STORAGE_COLLECTION_EMPTY || !card.attachment || card.read_only) {
        last_result = card.read_only ? COLLECTION_RESULT_READ_ONLY : COLLECTION_RESULT_STORAGE;
        return false;
    }
    size_t length = strnlen(name, TOTP_FIELD_MAX + 1);
    if (totp_validate_field((totp_text_t){name, length}, true) != TOTP_OK) return false;
    if (kdf_busy()) return wait_for_worker(WAIT_PREPARE, card.attachment, 0, pin, name);
    prepare_request_t request = {.attachment = card.attachment};
    memcpy(request.pin, pin, sizeof(request.pin));
    memcpy(request.name, name, length);
    last_result = COLLECTION_RESULT_NONE;
    dispatch_work(APP_EVENT_PIN_CONFIRMED, APP_EFFECT_PREPARE_COLLECTION, prepare_worker, &request, sizeof(request));
    vault_crypto_clear(&request, sizeof(request));
    return app_controller_session()->state == APP_STATE_PREPARING_COLLECTION;
}

bool collection_login(const uint8_t pin[VAULT_PIN_BYTES])
{
    app_state_t state = app_controller_session()->state;
    if (!pin || read_pending || (state != APP_STATE_LOCKED && state != APP_STATE_WRONG_PIN)) return false;
    if (!collection_root_available() || !collection_retry_available()) {
        last_result = collection_root_available() ? COLLECTION_RESULT_STORAGE : COLLECTION_RESULT_ROOT;
        return false;
    }
    storage_sd_snapshot_t card = storage_sd_snapshot();
    if (card.state != STORAGE_SD_READY || card.error != ESP_OK || !card.attachment) {
        last_result = COLLECTION_RESULT_STORAGE;
        return false;
    }
    if (card.busy) return wait_for_worker(WAIT_LOGIN, card.attachment, 0, pin, NULL);
    login_request_t request = {.attachment = card.attachment};
    memcpy(request.pin, pin, sizeof(request.pin));
    read_pending = app_workers_submit(APP_WORK_STORAGE_READ, read_login_worker, &request, sizeof(request));
    vault_crypto_clear(&request, sizeof(request));
    last_result = read_pending ? COLLECTION_RESULT_NONE : COLLECTION_RESULT_STORAGE;
    return read_pending;
}

static bool recovery_card_ready(storage_sd_snapshot_t card)
{
    if (!collection_root_available()) last_result = COLLECTION_RESULT_ROOT;
    else if (card.read_only) last_result = COLLECTION_RESULT_READ_ONLY;
    else if (!collection_retry_available() || card.state != STORAGE_SD_READY ||
             card.error != ESP_OK || !card.attachment) last_result = COLLECTION_RESULT_STORAGE;
    else return true;
    return false;
}

static bool recover_credential(const collection_recovery_credential_t *credential)
{
    if (app_controller_session()->state != APP_STATE_RECOVERY_MANUAL || read_pending) return false;
    storage_sd_snapshot_t card = storage_sd_snapshot();
    if (!recovery_card_ready(card)) return false;
    if (card.busy) return wait_for_worker(WAIT_RECOVER_READ, card.attachment, 0, credential, NULL);
    login_request_t request = {.attachment = card.attachment, .recovery = true, .credential = *credential};
    read_pending = app_workers_submit(APP_WORK_STORAGE_READ, read_login_worker, &request, sizeof(request));
    vault_crypto_clear(&request, sizeof(request));
    last_result = read_pending ? COLLECTION_RESULT_NONE : COLLECTION_RESULT_STORAGE;
    return read_pending;
}

bool collection_recover(const uint8_t key[VAULT_KEY_BYTES])
{
    if (!key) return false;
    collection_recovery_credential_t credential = {0};
    memcpy(credential.key, key, sizeof(credential.key));
    bool started = recover_credential(&credential);
    vault_crypto_clear(&credential, sizeof(credential));
    return started;
}

bool collection_recovery_scan(void)
{
    if (read_pending || waiting.action != WAIT_NONE) return false;
    if (!recovery_card_ready(storage_sd_snapshot())) return false;
    last_result = COLLECTION_RESULT_NONE;
    dispatch_work(APP_EVENT_START_RECOVERY_SCAN, APP_EFFECT_SCAN_RECOVERY, recovery_scan_worker, NULL, 0);
    return app_controller_session()->state == APP_STATE_RECOVERY_SCAN;
}

bool collection_recover_pin(const uint8_t pin[VAULT_PIN_BYTES])
{
    const app_session_t *session = app_controller_session();
    if (session->state != APP_STATE_CONFIRM_PIN || session->pin_context != APP_PIN_RECOVER_DEVICE ||
        recover_pin_pending || !pin) return false;
    storage_sd_snapshot_t card = storage_sd_snapshot();
    if (!recovery_card_ready(card)) return false;
    if (kdf_busy()) return wait_for_worker(WAIT_RECOVER_PIN, card.attachment, 0, pin, NULL);
    recover_pin_request_t request;
    memcpy(request.pin, pin, sizeof(request.pin));
    memcpy(request.dek, session_dek, sizeof(request.dek));
    recover_pin_pending = app_workers_submit(APP_WORK_KDF, recover_pin_worker, &request, sizeof(request));
    vault_crypto_clear(&request, sizeof(request));
    last_result = recover_pin_pending ? COLLECTION_RESULT_NONE : COLLECTION_RESULT_STORAGE;
    return recover_pin_pending;
}

static bool save_recovered(void)
{
    storage_sd_snapshot_t card = storage_sd_snapshot();
    if (!recovery_card_ready(card)) return false;
    if (card.busy) return wait_for_worker(WAIT_RECOVER_SAVE, card.attachment, 0, NULL, NULL);
    save_request_t request = {.attachment = card.attachment, .recovery = true};
    memcpy(request.dek, session_dek, sizeof(request.dek));
    memcpy(request.previous_mac, recovery_previous_mac, sizeof(request.previous_mac));
    dispatch_work(APP_EVENT_PIN_CONFIRMED, APP_EFFECT_SAVE, save_worker, &request, sizeof(request));
    vault_crypto_clear(&request, sizeof(request));
    vault_crypto_clear(recovery_previous_mac, sizeof(recovery_previous_mac));
    return app_controller_session()->state == APP_STATE_SAVING;
}

bool collection_acknowledge(void)
{
    if (app_controller_session()->state != APP_STATE_SHOW_RECOVERY_ONCE) return false;
    storage_sd_snapshot_t card = storage_sd_snapshot();
    if (card.state != STORAGE_SD_READY || card.error != ESP_OK || !card.attachment || card.read_only) {
        last_result = card.read_only ? COLLECTION_RESULT_READ_ONLY : COLLECTION_RESULT_STORAGE;
        return false;
    }
    if (card.busy) return wait_for_worker(WAIT_ACKNOWLEDGE, card.attachment, 0, NULL, NULL);
    save_request_t request = {.attachment = card.attachment};
    memcpy(request.dek, session_dek, sizeof(request.dek));
    last_result = COLLECTION_RESULT_NONE;
    dispatch_work(APP_EVENT_RECOVERY_ACKNOWLEDGED, APP_EFFECT_SAVE, save_worker, &request, sizeof(request));
    vault_crypto_clear(&request, sizeof(request));
    vault_crypto_clear(recovery_key, sizeof(recovery_key));
    vault_crypto_clear(recovery_id, sizeof(recovery_id));
    return app_controller_session()->state == APP_STATE_SAVING;
}

bool collection_recovery_text(char grouped[COLLECTION_GROUPED_CHARS + 1],
                              char uri[COLLECTION_RECOVERY_URI_MAX])
{
    if (app_controller_session()->state != APP_STATE_SHOW_RECOVERY_ONCE) return false;
    collection_encode_recovery(recovery_key, recovery_id, grouped, uri);
    return true;
}

static void dispatch_reply(app_event_kind_t kind, app_work_result_t *work, uint64_t delay)
{
    app_controller_dispatch((app_event_t){.kind = kind, .retry_delay_ms = delay,
        .epoch = {work->card_epoch, work->session_epoch, work->view_epoch}}, NULL);
}

static void resume_waiting(void)
{
    if (waiting.action == WAIT_NONE) return;
    const app_session_t *session = app_controller_session();
    storage_sd_snapshot_t card = storage_sd_snapshot();
    if (!app_epoch_equal(session->epoch, waiting.epoch) || session->state != waiting.state ||
        card.attachment != waiting.attachment) {
        vault_crypto_clear(&waiting, sizeof(waiting));
        return;
    }
    bool needs_kdf = waiting.action == WAIT_PREPARE || waiting.action == WAIT_RECOVER_PIN;
    if (needs_kdf ? kdf_busy() : card.busy) return;

    // Clear the slot before dispatch, which may synchronously clear session state.
    waiting_action_t action = waiting.action;
    app_epoch_t epoch = waiting.epoch;
    size_t index = waiting.index;
    uint8_t credential[sizeof(collection_recovery_credential_t)];
    char name[TOTP_FIELD_MAX + 1];
    memcpy(credential, waiting.credential, sizeof(credential));
    memcpy(name, waiting.name, sizeof(name));
    vault_crypto_clear(&waiting, sizeof(waiting));
    bool started = false;
    switch (action) {
    case WAIT_LOGIN: started = collection_login(credential); break;
    case WAIT_PREPARE: started = collection_prepare(credential, name); break;
    case WAIT_ACKNOWLEDGE: started = collection_acknowledge(); break;
    case WAIT_SAVE: started = collection_account_save(); break;
    case WAIT_DELETE: started = collection_account_delete(index); break;
    case WAIT_RECOVER_READ: {
        collection_recovery_credential_t recovery;
        memcpy(&recovery, credential, sizeof(recovery));
        started = recover_credential(&recovery);
        vault_crypto_clear(&recovery, sizeof(recovery));
        break;
    }
    case WAIT_RECOVER_PIN: started = collection_recover_pin(credential); break;
    case WAIT_RECOVER_SAVE: started = save_recovered(); break;
    case WAIT_NONE: break;
    }
    vault_crypto_clear(credential, sizeof(credential));
    vault_crypto_clear(name, sizeof(name));
    if (!started)
        app_controller_dispatch((app_event_t){.kind = APP_EVENT_STORAGE_FAILED, .epoch = epoch}, NULL);
}

void collection_update(void)
{
    uint64_t card_epoch = app_controller_session()->epoch.card;
    if (observed_card_epoch != card_epoch) {
        observed_card_epoch = card_epoch;
        last_result = COLLECTION_RESULT_NONE;
    }
    resume_waiting();
    app_work_result_t work;
    if (read_pending && !kdf_busy() && app_controller_poll(APP_WORK_STORAGE_READ, &work)) {
        read_pending = false;
        if (work.size == sizeof(login_request_t)) {
            login_request_t request;
            memcpy(&request, work.bytes, sizeof(request));
            if (request.recovery)
                dispatch_work(APP_EVENT_SUBMIT_RECOVERY_KEY, APP_EFFECT_VERIFY_RECOVERY, verify_recovery_worker,
                              &request, sizeof(request));
            else
                dispatch_work(APP_EVENT_SUBMIT_LOGIN_PIN, APP_EFFECT_VERIFY_UNLOCK_PIN, unlock_worker,
                              &request, sizeof(request));
            app_state_t expected = request.recovery ? APP_STATE_RECOVERING : APP_STATE_UNLOCKING;
            vault_crypto_clear(&request, sizeof(request));
            if (app_controller_session()->state != expected) clear_transfer();
        } else {
            last_result = COLLECTION_RESULT_STORAGE;
            clear_transfer();
        }
        app_workers_clear(&work, sizeof(work));
    }
    app_state_t state = app_controller_session()->state;
    if (state != APP_STATE_PREPARING_COLLECTION && state != APP_STATE_UNLOCKING && state != APP_STATE_SAVING &&
        state != APP_STATE_SCAN_ACCOUNT && state != APP_STATE_RECOVERY_SCAN &&
        state != APP_STATE_RECOVERING && !recover_pin_pending) return;
    app_work_kind_t lane = APP_WORK_KDF;
    if (state == APP_STATE_SAVING) lane = APP_WORK_STORAGE_WRITE;
    if (state == APP_STATE_SCAN_ACCOUNT || state == APP_STATE_RECOVERY_SCAN) lane = APP_WORK_CAMERA;
    if (!app_controller_poll(lane, &work)) return;
    if (state == APP_STATE_RECOVERY_SCAN) {
        if (work.size == sizeof(collection_recovery_credential_t)) {
            collection_recovery_credential_t credential;
            memcpy(&credential, work.bytes, sizeof(credential));
            dispatch_reply(APP_EVENT_RECOVERY_QR_ACCEPTED, &work, 0);
            if (!recover_credential(&credential))
                app_controller_dispatch((app_event_t){.kind = APP_EVENT_STORAGE_FAILED,
                    .epoch = app_controller_session()->epoch}, NULL);
            vault_crypto_clear(&credential, sizeof(credential));
        } else {
            last_result = COLLECTION_RESULT_CAMERA;
            dispatch_reply(APP_EVENT_RECOVERY_REJECTED, &work, 0);
        }
        app_workers_clear(&work, sizeof(work));
        return;
    }
    reply_t reply = {.status = COLLECTION_RESULT_STORAGE};
    if (work.size == sizeof(reply)) memcpy(&reply, work.bytes, sizeof(reply));
    if (reply.status == COLLECTION_RESULT_OK &&
        (state == APP_STATE_UNLOCKING || state == APP_STATE_SAVING)) {
        collection_records_t *next = take_records(&work);
        if (next) {
            collection_records_free(records);
            records = next;
        } else reply.status = COLLECTION_RESULT_STORAGE;
    }
    last_result = reply.status;
    app_event_kind_t event = APP_EVENT_STORAGE_FAILED;
    size_t duplicate_index = SIZE_MAX;
    if (recover_pin_pending) {
        recover_pin_pending = false;
        if (reply.status == COLLECTION_RESULT_OK) {
            memcpy(recovery_previous_mac, reply.previous_mac, sizeof(recovery_previous_mac));
            if (!save_recovered()) dispatch_reply(APP_EVENT_STORAGE_FAILED, &work, 0);
        } else dispatch_reply(APP_EVENT_STORAGE_FAILED, &work, 0);
        app_workers_clear(&reply, sizeof(reply));
        app_workers_clear(&work, sizeof(work));
        return;
    }
    if (state == APP_STATE_RECOVERING) {
        event = reply.status == COLLECTION_RESULT_OK ? APP_EVENT_RECOVERY_VERIFIED : APP_EVENT_RECOVERY_REJECTED;
        if (reply.status == COLLECTION_RESULT_OK) memcpy(session_dek, reply.dek, sizeof(session_dek));
    } else if (state == APP_STATE_SCAN_ACCOUNT) {
        event = APP_EVENT_ACCOUNT_QR_FAILED;
        if (reply.status == COLLECTION_RESULT_OK && records_available() &&
            take_scan_draft(&work, &draft)) {
            duplicate_index = collection_account_duplicate_index(records, SIZE_MAX, &draft);
            if (duplicate_index != SIZE_MAX) {
                last_result = COLLECTION_RESULT_DUPLICATE;
                totp_account_clear(&draft);
            } else {
                draft_index = SIZE_MAX;
                draft_valid = true;
                event = APP_EVENT_ACCOUNT_QR_ACCEPTED;
            }
        } else if (reply.status == COLLECTION_RESULT_OK) last_result = COLLECTION_RESULT_CAMERA;
    } else if (state == APP_STATE_PREPARING_COLLECTION) {
        event = reply.status == COLLECTION_RESULT_OK ? APP_EVENT_COLLECTION_PREPARED : APP_EVENT_COLLECTION_PREPARE_FAILED;
        if (reply.status == COLLECTION_RESULT_OK) {
            memcpy(session_dek, reply.dek, sizeof(session_dek));
            memcpy(recovery_key, reply.recovery, sizeof(recovery_key));
            memcpy(recovery_id, reply.id, sizeof(recovery_id));

        }
    } else if (state == APP_STATE_SAVING) {
        event = reply.status == COLLECTION_RESULT_OK ? APP_EVENT_SAVE_VERIFIED : APP_EVENT_SAVE_FAILED;
    } else if (reply.status == COLLECTION_RESULT_OK) {
        memcpy(session_dek, reply.dek, sizeof(session_dek));

        event = APP_EVENT_UNLOCK_VERIFIED;
    } else if (reply.status == COLLECTION_RESULT_WRONG_PIN || reply.status == COLLECTION_RESULT_RETRY) {
        event = APP_EVENT_UNLOCK_WRONG_PIN;
    } else if (reply.status == COLLECTION_RESULT_NO_DEVICE) event = APP_EVENT_UNLOCK_UNREGISTERED;
    else if (reply.status == COLLECTION_RESULT_CORRUPT) event = APP_EVENT_UNLOCK_CORRUPT;
    dispatch_reply(event, &work, reply.delay);
    // The failed-scan transition clears input. Keep only the saved record's index.
    if (duplicate_index != SIZE_MAX && app_controller_session()->state == APP_STATE_MANUAL_ACCOUNT)
        duplicate_scan_index = duplicate_index;
    app_workers_clear(&reply, sizeof(reply));
    app_workers_clear(&work, sizeof(work));
}
