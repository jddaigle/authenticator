#pragma once
#include "lvgl.h"

// All calls run on the LVGL/main task.
void scan_ui_render(lv_obj_t *parent, bool qvga);
void scan_ui_update(void);
void scan_ui_clear(void);
void scan_ui_before_render(void);
