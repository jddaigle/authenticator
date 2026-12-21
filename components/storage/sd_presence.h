#pragma once

#include <stdbool.h>
#include <stdint.h>

enum {
    SD_PRESENT_POLL_MS = 250,
    SD_ABSENT_POLL_MS = 1000,
    SD_HEALTH_DEADLINE_MS = 1000,
};

typedef enum {
    SD_PRESENCE_UNCHANGED,
    SD_PRESENCE_INSERTED,
    SD_PRESENCE_REMOVED,
    SD_PRESENCE_REPLACED,
} sd_presence_event_t;

typedef struct {
    uint64_t attachment;
    uint64_t checked_at_ms;
} sd_presence_t;

sd_presence_event_t sd_presence_observe(sd_presence_t *presence, uint64_t attachment,
                                       uint64_t checked_at_ms);
bool sd_presence_expired(const sd_presence_t *presence, uint64_t now_ms);
