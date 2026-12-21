#include "sd_presence.h"

sd_presence_event_t sd_presence_observe(sd_presence_t *presence, uint64_t attachment,
                                       uint64_t checked_at_ms)
{
    const uint64_t previous = presence->attachment;
    presence->attachment = attachment;
    presence->checked_at_ms = checked_at_ms;
    if (previous == attachment) {
        return SD_PRESENCE_UNCHANGED;
    }
    if (attachment == 0) {
        return SD_PRESENCE_REMOVED;
    }
    return previous == 0 ? SD_PRESENCE_INSERTED : SD_PRESENCE_REPLACED;
}

bool sd_presence_expired(const sd_presence_t *presence, uint64_t now_ms)
{
    return presence->attachment != 0 &&
           (now_ms < presence->checked_at_ms ||
            now_ms - presence->checked_at_ms >= SD_HEALTH_DEADLINE_MS);
}
