#pragma once

#include <stdbool.h>
#include <stdint.h>

enum {
    BOARD_PANEL_WIDTH = 320,
    BOARD_PANEL_HEIGHT = 480,
    BOARD_PANEL_STRIP_ROWS = 48,
    BOARD_DISPLAY_WIDTH = BOARD_PANEL_HEIGHT,
    BOARD_DISPLAY_HEIGHT = BOARD_PANEL_WIDTH,
};

// Physical panel remains in its native portrait addressing. Landscape
// coordinates use Waveshare's rotation 1 (raw y, native width - 1 - raw x).
bool board_landscape_touch(int raw_x, int raw_y, int *x, int *y);

typedef struct {
    bool pressed;
    unsigned misses;
} board_touch_filter_t;

// Keep a held contact across a single missing report.
bool board_touch_filter_update(board_touch_filter_t *filter, bool contact);

// Convert one complete native panel strip from the logical landscape frame.
// Both buffers contain raw RGB565 words, including LVGL's configured swap.
void board_landscape_strip(const uint16_t *frame, uint16_t *strip, unsigned native_y);
