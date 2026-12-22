#include "scanner_image.h"

void scanner_image_rotate_ccw(const uint8_t *source, unsigned source_width,
                              unsigned source_height, uint8_t *destination)
{
    const unsigned crop_x = (source_width - SCANNER_PREVIEW_HEIGHT) / 2;
    // Tile the transpose to keep both source and destination PSRAM accesses local.
    enum { TILE = 16 };
    for (unsigned top = 0; top < source_height; top += TILE) {
        for (unsigned left = 0; left < SCANNER_PREVIEW_HEIGHT; left += TILE) {
            for (unsigned y = top; y < top + TILE; y++) {
                const uint8_t *row = source + y * source_width + crop_x;
                for (unsigned x = left; x < left + TILE; x++) {
                    destination[(SCANNER_PREVIEW_HEIGHT - 1 - x) * source_height + y] = row[x];
                }
            }
        }
    }
}
