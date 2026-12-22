#pragma once

#include <stdbool.h>
#include <stdint.h>

enum {
    SCANNER_PREVIEW_WIDTH = 480,
    SCANNER_PREVIEW_HEIGHT = 320,
    SCANNER_PREVIEW_BYTES = SCANNER_PREVIEW_WIDTH * SCANNER_PREVIEW_HEIGHT,
    SCANNER_QVGA_PREVIEW_WIDTH = 240,
};

// Rotate the centered 320-pixel-wide camera crop counterclockwise, at 1:1.
// VGA (640x480) fills the display; QVGA (320x240) retains the entire image.
void scanner_image_rotate_ccw(const uint8_t *source, unsigned source_width,
                              unsigned source_height, uint8_t *destination);
