#include "board_display.h"
#include <assert.h>
#include <stdio.h>

static uint16_t frame[BOARD_DISPLAY_WIDTH * BOARD_DISPLAY_HEIGHT];
static uint16_t strip[BOARD_PANEL_WIDTH * BOARD_PANEL_STRIP_ROWS];

int main(void)
{
    for (unsigned y = 0; y < BOARD_DISPLAY_HEIGHT; y++) {
        for (unsigned x = 0; x < BOARD_DISPLAY_WIDTH; x++) {
            // A non-symmetric pattern catches transposed/reversed strips.
            frame[y * BOARD_DISPLAY_WIDTH + x] = (uint16_t)(x * 29 + y * 173);
        }
    }
    for (unsigned native_y = 0; native_y < BOARD_PANEL_HEIGHT; native_y += BOARD_PANEL_STRIP_ROWS) {
        board_landscape_strip(frame, strip, native_y);
        for (unsigned dy = 0; dy < BOARD_PANEL_STRIP_ROWS; dy++) {
            for (unsigned px = 0; px < BOARD_PANEL_WIDTH; px++) {
                int x, y;
                assert(board_landscape_touch((int)px, (int)(native_y + dy), &x, &y));
                assert(x == (int)(native_y + dy) && y == BOARD_DISPLAY_HEIGHT - 1 - (int)px);
                assert(strip[dy * BOARD_PANEL_WIDTH + px] == frame[y * BOARD_DISPLAY_WIDTH + x]);
            }
        }
    }
    int x, y;
    assert(board_landscape_touch(0, 0, &x, &y) && x == 0 && y == 319);
    assert(board_landscape_touch(319, 0, &x, &y) && x == 0 && y == 0);
    assert(board_landscape_touch(0, 479, &x, &y) && x == 479 && y == 319);
    assert(board_landscape_touch(319, 479, &x, &y) && x == 479 && y == 0);
    assert(!board_landscape_touch(-1, 0, &x, &y));
    assert(!board_landscape_touch(320, 0, &x, &y));
    assert(!board_landscape_touch(0, 480, &x, &y));
    puts("PASS: all 153600 landscape pixels, inverse touch mapping, corners and invalid input");

    board_touch_filter_t filter = {0};
    assert(!board_touch_filter_update(&filter, false));
    assert(board_touch_filter_update(&filter, true));
    assert(board_touch_filter_update(&filter, false)); // transient missed report
    assert(board_touch_filter_update(&filter, true));
    assert(board_touch_filter_update(&filter, false));
    assert(!board_touch_filter_update(&filter, false)); // confirmed release
    assert(board_touch_filter_update(&filter, true)); // intentional repeated tap
    assert(board_touch_filter_update(&filter, false));
    assert(!board_touch_filter_update(&filter, false));
    assert(!board_touch_filter_update(&filter, false));
    puts("PASS: touch release debounce and deliberate repeated taps");
}
