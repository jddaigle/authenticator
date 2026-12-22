#pragma once
#include "lvgl.h"
#include "app_session.h"

void collection_ui_init(lv_obj_t *diagnostics);
void collection_ui_show(void);
void collection_ui_update(void);
void collection_ui_redraw(void);
void collection_ui_clear(app_effects_t effects);
