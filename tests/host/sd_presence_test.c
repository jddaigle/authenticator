#include "sd_presence.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    sd_presence_t state = {0};
    assert(!sd_presence_expired(&state, 10000));
    assert(sd_presence_observe(&state, 1, 1000) == SD_PRESENCE_INSERTED);
    assert(!sd_presence_expired(&state, 1999));
    assert(sd_presence_expired(&state, 2000));
    assert(sd_presence_observe(&state, 1, 1500) == SD_PRESENCE_UNCHANGED);
    assert(!sd_presence_expired(&state, 2499));
    assert(sd_presence_observe(&state, 2, 1600) == SD_PRESENCE_REPLACED);
    assert(sd_presence_observe(&state, 0, 1700) == SD_PRESENCE_REMOVED);
    assert(sd_presence_observe(&state, 3, 1800) == SD_PRESENCE_INSERTED);
    assert(sd_presence_expired(&state, 1799));
    puts("PASS: card presence, replacement, and health deadline");
}
