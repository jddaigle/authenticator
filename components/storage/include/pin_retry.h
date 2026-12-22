#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "vault_crypto.h"

enum { PIN_RETRY_SLOTS = 8, PIN_RETRY_VERSION = 1 };

// All persisted fields have explicit byte widths and no implicit padding.
typedef struct {
    uint8_t id[VAULT_ID_BYTES];
    uint8_t failures;
    uint8_t used;
} pin_retry_entry_t;

typedef struct {
    uint8_t version;
    uint8_t global_failures;
    uint8_t next;
    uint8_t reserved;
    pin_retry_entry_t entries[PIN_RETRY_SLOTS];
} pin_retry_record_t;

typedef struct {
    pin_retry_record_t record;
    uint64_t deadlines[PIN_RETRY_SLOTS];
    uint64_t global_deadline;
} pin_retry_policy_t;

void pin_retry_new(pin_retry_policy_t *policy);
bool pin_retry_load(pin_retry_policy_t *policy, const pin_retry_record_t *record, uint64_t now);
uint64_t pin_retry_remaining(const pin_retry_policy_t *policy, const uint8_t *id, uint64_t now);
bool pin_retry_charge(pin_retry_policy_t *policy, const uint8_t *id, uint64_t now);
void pin_retry_clear_success(pin_retry_policy_t *policy, const uint8_t *id);

// NVS adapter. Only mutation calls perform durable writes. All calls may be
// made from main or worker tasks; a failed persistence operation fails closed.
bool pin_retry_init(void);
bool pin_retry_wait(const uint8_t *id, uint64_t *remaining_ms);
bool pin_retry_start_attempt(const uint8_t *id, uint64_t *remaining_ms);
bool pin_retry_success(const uint8_t *id);
