#pragma once
#include "lvgl.h"
#include <stdint.h>

enum { UI_ACCENT_GREEN = 0xB5F52B, UI_NUMPAD_WIDTH = 300, UI_NUMPAD_BACKSPACE = 10 };

// Transparent layout containers keep scrolling on the screen itself.
static inline lv_obj_t *ui_flow(lv_obj_t *parent, lv_flex_flow_t flow,
                                lv_coord_t width, lv_coord_t height, lv_coord_t gap)
{
    lv_obj_t *object = lv_obj_create(parent);
    lv_obj_set_size(object, width, height);
    lv_obj_set_flex_flow(object, flow);
    lv_obj_set_style_pad_all(object, 0, 0);
    lv_obj_set_style_pad_row(object, gap, 0);
    lv_obj_set_style_pad_column(object, gap, 0);
    lv_obj_set_style_bg_opa(object, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(object, 0, 0);
    lv_obj_clear_flag(object, LV_OBJ_FLAG_SCROLLABLE);
    return object;
}

static inline lv_obj_t *ui_button(lv_obj_t *parent, const char *text, lv_event_cb_t callback, void *data)
{
    lv_obj_t *object = lv_btn_create(parent);
    lv_obj_set_size(object, LV_PCT(100), 44);
    lv_obj_set_style_bg_color(object, lv_color_hex(0x252B32), LV_STATE_DEFAULT);
    lv_obj_set_style_bg_color(object, lv_color_hex(0x343B44), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(object, lv_color_hex(0x343B44), LV_STATE_DEFAULT);
    lv_obj_set_style_border_color(object, lv_color_hex(UI_ACCENT_GREEN), LV_STATE_PRESSED);
    lv_obj_set_style_border_width(object, 1, 0);
    lv_obj_set_style_shadow_width(object, 0, 0);
    lv_obj_set_style_radius(object, 7, 0);
    lv_obj_set_style_opa(object, LV_OPA_50, LV_STATE_DISABLED);
    lv_obj_t *caption = lv_label_create(object);
    lv_label_set_text(caption, text);
    lv_obj_set_style_text_color(caption, lv_color_hex(0xF2F4F6), 0);
    lv_obj_center(caption);
    lv_obj_add_event_cb(object, callback, LV_EVENT_CLICKED, data);
    return object;
}

static inline void ui_primary(lv_obj_t *object)
{
    lv_obj_set_style_bg_color(object, lv_color_hex(UI_ACCENT_GREEN), LV_STATE_DEFAULT);
    lv_obj_set_style_bg_color(object, lv_color_hex(0x9DD520), LV_STATE_PRESSED);
    lv_obj_set_style_border_width(object, 0, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(object, 0), lv_color_hex(0x101216), 0);
}

static inline void ui_numeric_keypad(lv_obj_t *parent, lv_event_cb_t clicked)
{
    static const char *const captions[] = {
        "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", LV_SYMBOL_BACKSPACE,
    };
    static const unsigned digits[][3] = {{1, 2, 3}, {4, 5, 6}, {7, 8, 9}, {0, UI_NUMPAD_BACKSPACE}};
    lv_obj_t *keys = ui_flow(parent, LV_FLEX_FLOW_COLUMN, UI_NUMPAD_WIDTH, LV_PCT(100), 6);
    for (unsigned row = 0; row < 4; row++) {
        lv_obj_t *line = ui_flow(keys, LV_FLEX_FLOW_ROW, LV_PCT(100), 0, 6);
        lv_obj_set_flex_grow(line, 1);
        unsigned columns = row == 3 ? 2 : 3;
        for (unsigned column = 0; column < columns; column++) {
            unsigned digit = digits[row][column];
            lv_obj_t *key = ui_button(line, captions[digit], clicked, (void *)(uintptr_t)digit);
            lv_obj_set_size(key, digit == 0 ? 198 : 96, LV_PCT(100));
#if LV_FONT_MONTSERRAT_20
            lv_obj_set_style_text_font(lv_obj_get_child(key, 0), &lv_font_montserrat_20, 0);
#endif
        }
    }
}

static inline void ui_base32_keypad(lv_obj_t *parent, lv_event_cb_t clicked, lv_coord_t height)
{
    static const char *const keys[] = {
        "A","B","C","D","E","F","G","H","\n",
        "I","J","K","L","M","N","O","P","\n",
        "Q","R","S","T","U","V","W","X","\n",
        "Y","Z","2","3","4","5","6","7","\n",
        "Delete","Done",""
    };
    lv_obj_t *matrix = lv_btnmatrix_create(parent);
    lv_obj_set_size(matrix, LV_PCT(100), height);
    lv_btnmatrix_set_map(matrix, (const char **)keys);
    lv_obj_add_event_cb(matrix, clicked, LV_EVENT_VALUE_CHANGED, NULL);
}
