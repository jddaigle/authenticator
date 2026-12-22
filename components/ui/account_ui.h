#pragma once
#include "lvgl.h"
#include "app_session.h"

void account_ui_render(lv_obj_t *parent, app_state_t state, bool duplicate_scan,
                       lv_event_cb_t settings_clicked);
void account_ui_update(int64_t utc);
void account_ui_scan_update(void);
void account_ui_keyboard_update(void);
void account_ui_before_render(void);
void account_ui_clear(app_effects_t effects);
