#include "pin_retry.h"
#include "collection.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void retries(void)
{
    pin_retry_policy_t policy, restarted;
    pin_retry_new(&policy);
    uint8_t id[VAULT_ID_BYTES] = {1}, other[VAULT_ID_BYTES] = {2};
    uint64_t now = 1000;
    for (unsigned i = 0; i < 4; i++) {
        assert(pin_retry_charge(&policy, id, now));
        assert(!pin_retry_remaining(&policy, id, now));
    }
    assert(pin_retry_charge(&policy, id, now));
    assert(pin_retry_remaining(&policy, id, now) == 30000);
    assert(!pin_retry_charge(&policy, id, now + 29999));
    assert(pin_retry_remaining(&policy, id, now + 10000) == 20000);
    assert(!pin_retry_remaining(&policy, other, now));
    // Persisted state reloads a full penalty on power loss, even if a
    // previous power cycle elapsed most of the delay.
    assert(pin_retry_load(&restarted, &policy.record, 0));
    assert(pin_retry_remaining(&restarted, id, 0) == 30000);
    assert(!pin_retry_charge(&restarted, id, 29999));
    assert(pin_retry_charge(&restarted, id, 30000));
    assert(pin_retry_remaining(&restarted, id, 30000) == 60000);
    now = 30000;
    for (unsigned i = 0; i < 12; i++) {
        now += pin_retry_remaining(&restarted, id, now);
        assert(pin_retry_charge(&restarted, id, now));
    }
    assert(pin_retry_remaining(&restarted, id, now) == 300000);
    assert(pin_retry_remaining(&restarted, other, now) == 300000);
    pin_retry_clear_success(&restarted, id);
    assert(!pin_retry_remaining(&restarted, id, now));
    assert(!pin_retry_remaining(&restarted, other, now));
    assert(pin_retry_load(&policy, &restarted.record, 0));
    assert(!pin_retry_remaining(&policy, id, 0));

    // Rotating untrusted header IDs cannot bypass the global rate limit.
    pin_retry_new(&policy);
    for (unsigned i = 0; i < 10; i++) {
        id[0] = (uint8_t)i;
        assert(pin_retry_charge(&policy, id, 0));
    }
    id[0] = 0xff;
    assert(pin_retry_remaining(&policy, id, 0) == 30000);
    assert(!pin_retry_charge(&policy, id, 0));
    assert(pin_retry_load(&restarted, &policy.record, 100));
    assert(pin_retry_remaining(&restarted, id, 100) == 30000);
    pin_retry_record_t invalid = policy.record;
    invalid.version = 9;
    assert(!pin_retry_load(&restarted, &invalid, 0));
    invalid = policy.record;
    invalid.entries[1] = invalid.entries[0];
    assert(!pin_retry_load(&restarted, &invalid, 0));
    invalid = policy.record;
    invalid.global_failures = 255;
    assert(!pin_retry_load(&restarted, &invalid, 0));
}

static void recovery_encoding(void)
{
    uint8_t key[32], id[16];
    for (unsigned i = 0; i < sizeof(key); i++) key[i] = (uint8_t)i;
    for (unsigned i = 0; i < sizeof(id); i++) id[i] = (uint8_t)i;
    char grouped[COLLECTION_GROUPED_CHARS + 1], uri[COLLECTION_RECOVERY_URI_MAX];
    collection_encode_recovery(key, id, grouped, uri);
    assert(!strcmp(grouped, "AAAQ EAYE AUDA OCAJ BIFQ YDIO B4IB CEQT CQKR MFYY DENB WHA5 DYPQ"));
    assert(!strcmp(uri, "totpvault-recovery:v1:000102030405060708090a0b0c0d0e0f:AAAQEAYEAUDAOCAJBIFQYDIOB4IBCEQTCQKRMFYYDENBWHA5DYPQ"));
    assert(strlen(grouped) == COLLECTION_GROUPED_CHARS);
    uint8_t decoded[VAULT_KEY_BYTES];
    assert(collection_decode_recovery(grouped, decoded));
    assert(!memcmp(decoded, key, sizeof(key)));
    assert(collection_decode_recovery(strrchr(uri, ':') + 1, decoded));
    assert(!memcmp(decoded, key, sizeof(key)));
    collection_recovery_credential_t credential;
    assert(collection_parse_recovery_qr(uri, strlen(uri), &credential));
    assert(credential.has_id && !memcmp(credential.id, id, sizeof(id)) &&
           !memcmp(credential.key, key, sizeof(key)));
    assert(!collection_parse_recovery_qr(uri, strlen(uri) - 1, &credential));
    uri[20] = '2';
    assert(!collection_parse_recovery_qr(uri, strlen(uri), &credential));
    uri[20] = '1';
    uri[strlen(uri) - 1] = 'R';
    assert(!collection_parse_recovery_qr(uri, strlen(uri), &credential));
    grouped[COLLECTION_GROUPED_CHARS - 1] = 'R';
    assert(!collection_decode_recovery(grouped, decoded));
    assert(!memcmp(decoded, (uint8_t[VAULT_KEY_BYTES]){0}, sizeof(decoded)));
    assert(!collection_decode_recovery("ABC", decoded));
    grouped[COLLECTION_GROUPED_CHARS - 1] = '0';
    assert(!collection_decode_recovery(grouped, decoded));
}

int main(void)
{
    retries();
    recovery_encoding();
    puts("PASS: capped per-vault and global retry policy, restart cooldown, corruption, canonical recovery encoding");
}
