#pragma once
#include "lvgl.h"
#include "app_session.h"

void account_ui_render(lv_obj_t *parent, app_state_t state);
void account_ui_update(int64_t utc);
void account_ui_scan_update(void);
void account_ui_before_render(void);
void account_ui_clear(app_effects_t effects);
