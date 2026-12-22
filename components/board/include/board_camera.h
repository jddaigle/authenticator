#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef enum {
    BOARD_CAMERA_VGA,
    BOARD_CAMERA_QVGA,
} board_camera_resolution_t;

typedef struct {
    const uint8_t *pixels;
    size_t length;
    unsigned width;
    unsigned height;
} board_camera_frame_t;

// Camera worker only. The frame is grayscale, borrowed until the next
// capture or stop. The driver owns one framebuffer; no caller frees it.
esp_err_t board_camera_start(board_camera_resolution_t resolution);
// OV5640 sensor controls, applied on the camera worker between frames.
esp_err_t board_camera_set_image_controls(int brightness, int contrast, int exposure);
esp_err_t board_camera_capture(board_camera_frame_t *frame);
esp_err_t board_camera_stop(void);
