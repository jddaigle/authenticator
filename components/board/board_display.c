#include "board_display.h"

bool board_landscape_touch(int raw_x, int raw_y, int *x, int *y)
{
    if (!x || !y || raw_x < 0 || raw_x >= BOARD_PANEL_WIDTH ||
        raw_y < 0 || raw_y >= BOARD_PANEL_HEIGHT) return false;
    *x = raw_y;
    *y = BOARD_PANEL_WIDTH - 1 - raw_x;
    return true;
}

bool board_touch_filter_update(board_touch_filter_t *filter, bool contact)
{
    if (contact) {
        filter->pressed = true;
        filter->misses = 0;
    } else if (filter->pressed && ++filter->misses >= 2) {
        filter->pressed = false;
        filter->misses = 0;
    }
    return filter->pressed;
}

void board_landscape_strip(const uint16_t *frame, uint16_t *strip, unsigned native_y)
{
    // Read contiguous groups of landscape pixels from PSRAM. Write the
    // transpose into the existing internal DMA strip, reversing native x.
    for (unsigned y = 0; y < BOARD_DISPLAY_HEIGHT; y++) {
        const uint16_t *source = frame + y * BOARD_DISPLAY_WIDTH + native_y;
        unsigned native_x = BOARD_PANEL_WIDTH - 1 - y;
        for (unsigned offset = 0; offset < BOARD_PANEL_STRIP_ROWS; offset++) {
            strip[offset * BOARD_PANEL_WIDTH + native_x] = source[offset];
        }
    }
}
