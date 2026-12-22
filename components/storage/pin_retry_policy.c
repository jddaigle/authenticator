#include "pin_retry.h"

#include <string.h>

enum { MAX_FAILURES = 14, MAX_DELAY_MS = 300000 };

static uint64_t delay_for(unsigned failures, unsigned threshold)
{
    if (failures < threshold) return 0;
    unsigned exponent = failures - threshold;
    uint64_t delay = UINT64_C(30000) << exponent;
    return delay > MAX_DELAY_MS ? MAX_DELAY_MS : delay;
}

static unsigned find(const pin_retry_policy_t *policy, const uint8_t *id)
{
    for (unsigned i = 0; i < PIN_RETRY_SLOTS; i++) {
        const pin_retry_entry_t *entry = &policy->record.entries[i];
        if (entry->used && !memcmp(entry->id, id, VAULT_ID_BYTES)) return i;
    }
    return PIN_RETRY_SLOTS;
}

static uint64_t remaining(uint64_t deadline, uint64_t now)
{
    return deadline > now ? deadline - now : 0;
}

static uint64_t deadline_at(uint64_t now, uint64_t delay)
{
    return delay > UINT64_MAX - now ? UINT64_MAX : now + delay;
}

void pin_retry_new(pin_retry_policy_t *policy)
{
    memset(policy, 0, sizeof(*policy));
    policy->record.version = PIN_RETRY_VERSION;
}

bool pin_retry_load(pin_retry_policy_t *policy, const pin_retry_record_t *record, uint64_t now)
{
    if (record->version != PIN_RETRY_VERSION || record->global_failures > MAX_FAILURES ||
        record->next >= PIN_RETRY_SLOTS || record->reserved) return false;
    for (unsigned i = 0; i < PIN_RETRY_SLOTS; i++) {
        const pin_retry_entry_t *entry = &record->entries[i];
        if (entry->used > 1 || entry->failures > MAX_FAILURES || (!entry->used && entry->failures)) return false;
        for (unsigned j = 0; entry->used && j < i; j++) {
            if (record->entries[j].used && !memcmp(entry->id, record->entries[j].id, VAULT_ID_BYTES)) return false;
        }
    }
    pin_retry_new(policy);
    policy->record = *record;
    for (unsigned i = 0; i < PIN_RETRY_SLOTS; i++)
        policy->deadlines[i] = deadline_at(now, delay_for(record->entries[i].failures, 5));
    policy->global_deadline = deadline_at(now, delay_for(record->global_failures, 10));
    return true;
}

uint64_t pin_retry_remaining(const pin_retry_policy_t *policy, const uint8_t *id, uint64_t now)
{
    unsigned index = find(policy, id);
    uint64_t local = index < PIN_RETRY_SLOTS ? remaining(policy->deadlines[index], now) : 0;
    uint64_t global = remaining(policy->global_deadline, now);
    return local > global ? local : global;
}

bool pin_retry_charge(pin_retry_policy_t *policy, const uint8_t *id, uint64_t now)
{
    if (pin_retry_remaining(policy, id, now)) return false;
    unsigned index = find(policy, id);
    if (index == PIN_RETRY_SLOTS) {
        // Reuse an empty slot first, then the oldest eligible ring position.
        for (unsigned i = 0; i < PIN_RETRY_SLOTS; i++) {
            unsigned slot = (policy->record.next + i) % PIN_RETRY_SLOTS;
            if (!policy->record.entries[slot].used) {
                index = slot;
                break;
            }
        }
        if (index == PIN_RETRY_SLOTS) {
            for (unsigned i = 0; i < PIN_RETRY_SLOTS; i++) {
                unsigned slot = (policy->record.next + i) % PIN_RETRY_SLOTS;
                if (!remaining(policy->deadlines[slot], now)) {
                    index = slot;
                    break;
                }
            }
        }
        if (index == PIN_RETRY_SLOTS) return false;
        policy->record.entries[index] = (pin_retry_entry_t){.used = 1};
        memcpy(policy->record.entries[index].id, id, VAULT_ID_BYTES);
        policy->record.next = (index + 1) % PIN_RETRY_SLOTS;
    }
    pin_retry_entry_t *entry = &policy->record.entries[index];
    if (entry->failures < MAX_FAILURES) entry->failures++;
    if (policy->record.global_failures < MAX_FAILURES) policy->record.global_failures++;
    policy->deadlines[index] = deadline_at(now, delay_for(entry->failures, 5));
    policy->global_deadline = deadline_at(now, delay_for(policy->record.global_failures, 10));
    return true;
}

void pin_retry_clear_success(pin_retry_policy_t *policy, const uint8_t *id)
{
    unsigned index = find(policy, id);
    if (index < PIN_RETRY_SLOTS) {
        memset(&policy->record.entries[index], 0, sizeof(policy->record.entries[index]));
        policy->deadlines[index] = 0;
    }
    policy->record.global_failures = 0;
    policy->global_deadline = 0;
}
