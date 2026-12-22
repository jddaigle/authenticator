#pragma once
#include "lvgl.h"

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
    lv_obj_set_style_border_color(object, lv_color_hex(0xB5F52B), LV_STATE_PRESSED);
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
    lv_obj_set_style_bg_color(object, lv_color_hex(0xB5F52B), LV_STATE_DEFAULT);
    lv_obj_set_style_bg_color(object, lv_color_hex(0x9DD520), LV_STATE_PRESSED);
    lv_obj_set_style_border_width(object, 0, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(object, 0), lv_color_hex(0x101216), 0);
}
