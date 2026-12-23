#include "account_model.h"
#include "vault_vector.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static totp_text_t text(const char *value)
{
    return (totp_text_t){value, strlen(value)};
}
static bool rng(void *context, uint8_t *out, size_t length)
{
    unsigned *counter = context;
    memset(out, ++*counter, length);
    return true;
}

int main(void)
{
    const uint8_t *fixture = expected_snapshot;
    size_t fixture_length = sizeof(expected_snapshot);
    uint8_t recovery_key[VAULT_KEY_BYTES], dek[VAULT_KEY_BYTES], plain[1024], file[4096];
    memset(recovery_key, 0xd1, sizeof(recovery_key));
    vault_access_t recovery = {.type = VAULT_RECOVERY, .secret = recovery_key};
    vault_info_t info;
    assert(vault_open(fixture, fixture_length, &recovery, dek, plain, sizeof(plain), &info) == VAULT_OK);
    collection_records_t *original = collection_records_decode(plain, info.payload_length, &info,
        fixture + fixture_length - VAULT_MANIFEST_BYTES);
    assert(original && original->count == 1 && !strcmp(original->name, "Test"));
    totp_account_t draft;
    const char *rfc_secret = "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ";
    assert(collection_account_parse(original, SIZE_MAX, text("Lab"), text("user"), text(rfc_secret),
        true, TOTP_SHA1, 8, 30, &draft) == ACCOUNT_CHANGE_DUPLICATE);
    assert(collection_account_parse(original, SIZE_MAX, text("New"), text("User"), text("NOT-BASE32!"),
        true, TOTP_SHA1, 8, 30, &draft) == ACCOUNT_CHANGE_INVALID);
    assert(collection_account_parse(original, SIZE_MAX, text("New"), text("User"), text(rfc_secret),
        true, TOTP_SHA1, 8, 30, &draft) == ACCOUNT_CHANGE_OK);
    uint8_t id[VAULT_ID_BYTES] = {0x93};
    collection_records_t *added;
    assert(collection_records_change(original, SIZE_MAX, &draft, original->items[0].id, false, &added) == ACCOUNT_CHANGE_INVALID);
    assert(collection_records_change(original, SIZE_MAX, &draft, id, false, &added) == ACCOUNT_CHANGE_OK);
    assert(original->count == 1 && added->count == 2 && !memcmp(added->items[1].id, id, sizeof(id)));
    assert(collection_account_duplicate_index(added, SIZE_MAX, &original->items[0].account) == 0);
    assert(collection_account_duplicate_index(added, SIZE_MAX, &draft) == 1);
    assert(collection_account_duplicate_index(added, 1, &draft) == SIZE_MAX);
    assert(!memcmp(&original->items[0], &added->items[0], sizeof(vault_account_t)));

    app_session_t session;
    app_session_init(&session, 0);
    session.state = APP_STATE_UNLOCKED;
    session.media = APP_MEDIA_REGISTERED;
    session.authenticated = true;
    session.clock_trusted = true;
    totp_cache_t cache = {0};
    totp_display_t display;
    assert(totp_refresh(&session, session.epoch, &added->items[1].account, 1, 59, &cache, &display) == TOTP_OK);
    assert(!strcmp(display.code, "94287082") && display.seconds_left == 1);
    session.clock_trusted = false;
    assert(totp_refresh(&session, session.epoch, &added->items[1].account, 1, 59, &cache, &display) == TOTP_ACCESS_DENIED);
    assert(!cache.valid && !display.code[0]);

    size_t payload_length, file_length;
    unsigned counter = 21;
    assert(vault_payload_encode(added->name, added->items, added->count, plain, sizeof(plain), &payload_length) == VAULT_OK);
    assert(vault_set_payload(rng, &counter, fixture, fixture_length, dek, plain, payload_length,
        file, sizeof(file), &file_length) == VAULT_OK);
    assert(!memcmp(file + VAULT_HEADER_BYTES, fixture + VAULT_HEADER_BYTES, 2 * VAULT_SLOT_BYTES));
    assert(vault_open_dek(file, file_length, dek, plain, sizeof(plain), &info) == VAULT_OK && info.generation == 2);
    collection_records_t *reloaded = collection_records_decode(plain, info.payload_length, &info,
        file + file_length - VAULT_MANIFEST_BYTES);
    assert(reloaded && reloaded->count == 2 && !memcmp(reloaded->items[1].id, id, sizeof(id)));

    // A metadata edit preserves the account's stable ID and original secret.
    assert(collection_account_parse(reloaded, 1, text("Renamed"), text("User"), text(""), false,
        TOTP_SHA256, 6, 60, &draft) == ACCOUNT_CHANGE_OK);
    collection_records_t *edited;
    assert(collection_records_change(reloaded, 1, &draft, NULL, false, &edited) == ACCOUNT_CHANGE_OK);
    assert(!memcmp(edited->items[1].id, id, sizeof(id)));
    assert(edited->items[1].account.secret_length == reloaded->items[1].account.secret_length);
    assert(!memcmp(edited->items[1].account.secret, reloaded->items[1].account.secret, TOTP_SECRET_MAX));
    assert(collection_account_parse(edited, 1, text("Renamed"), text("User"), text("JBSWY3DPEHPK3PXP"),
        false, TOTP_SHA1, 6, 30, &draft) == ACCOUNT_CHANGE_INVALID);
    assert(collection_account_parse(edited, 1, text("Renamed"), text("User"), text("JBSWY3DPEHPK3PXP"),
        true, TOTP_SHA1, 6, 30, &draft) == ACCOUNT_CHANGE_OK);
    collection_records_t *replaced;
    assert(collection_records_change(edited, 1, &draft, NULL, false, &replaced) == ACCOUNT_CHANGE_OK);
    assert(!memcmp(replaced->items[1].id, id, sizeof(id)));
    assert(memcmp(replaced->items[1].account.secret, edited->items[1].account.secret, TOTP_SECRET_MAX));
    collection_records_t *deleted;
    assert(collection_records_change(replaced, 1, NULL, NULL, true, &deleted) == ACCOUNT_CHANGE_OK);
    assert(deleted->count == 1 && !memcmp(deleted->items[0].id, original->items[0].id, VAULT_ID_BYTES));
    assert(vault_payload_encode("Empty", NULL, 0, plain, sizeof(plain), &payload_length) == VAULT_OK);
    collection_records_t *empty = collection_records_decode(plain, payload_length, &info, original->manifest);
    assert(empty && empty->count == 0 && !strcmp(empty->name, "Empty"));
    collection_records_free(empty);
    collection_records_free(original);
    collection_records_free(added);
    collection_records_free(reloaded);
    collection_records_free(edited);
    collection_records_free(replaced);
    collection_records_free(deleted);
    totp_account_clear(&draft);
    puts("PASS: account add, duplicate rejection, edit, explicit secret replacement, delete, authenticated reload, RFC code and clock gate");
}
