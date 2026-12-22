#include "panel_tests.h"
#include "board_status.h"
#include "board_display.h"
#include "esp_log.h"

static const char *TAG = "panel_test";
static lv_obj_t *dashboard;
static lv_obj_t *test_screen;
static lv_obj_t *color_label;
static lv_obj_t *target;
static lv_obj_t *touch_feedback;
static unsigned step;

static const struct {
    uint32_t rgb;
    const char *label;
} colors[] = {
    {0xff0000, "Red"}, {0x00ff00, "Green"}, {0x0000ff, "Blue"},
    {0xffffff, "White"}, {0x000000, "Black"},
};

static const lv_point_t points[] = {
    {27, 78}, {BOARD_DISPLAY_WIDTH - 28, 78}, {BOARD_DISPLAY_WIDTH / 2, BOARD_DISPLAY_HEIGHT / 2},
    {27, BOARD_DISPLAY_HEIGHT - 77}, {BOARD_DISPLAY_WIDTH - 28, BOARD_DISPLAY_HEIGHT - 77},
};
enum { TOLERANCE = 18 };

static lv_obj_t *add_button(lv_obj_t *parent, const char *caption, lv_event_cb_t click)
{
    lv_obj_t *button = lv_btn_create(parent);
    lv_obj_set_size(button, LV_PCT(100), 42);
    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, caption);
    lv_obj_center(label);
    lv_obj_add_event_cb(button, click, LV_EVENT_CLICKED, NULL);
    return button;
}

static void return_to_dashboard(lv_event_t *event)
{
    lv_scr_load_anim(dashboard, LV_SCR_LOAD_ANIM_NONE, 0, 0, true);
}

static void open_test(void)
{
    dashboard = lv_scr_act();
    test_screen = lv_obj_create(NULL);
    lv_obj_clear_flag(test_screen, LV_OBJ_FLAG_SCROLLABLE);
    step = 0;
}

static void show_color(void)
{
    // Full-screen fills with a small label for navigation.
    lv_obj_set_style_bg_color(test_screen, lv_color_hex(colors[step].rgb), 0);
    lv_obj_set_style_text_color(color_label, lv_color_hex(step == 2 || step == 4 ? 0xffffff : 0),
                                0);
    lv_label_set_text_fmt(color_label, "%s   /   %s", colors[step].label,
                          step == 4 ? "Tap to return" : "Tap for next color");
}

static void next_color(lv_event_t *event)
{
    if (++step == sizeof(colors) / sizeof(colors[0])) {
        return_to_dashboard(event);
        return;
    }
    show_color();
}

static void start_colors(lv_event_t *event)
{
    open_test();
    lv_obj_add_flag(test_screen, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(test_screen, next_color, LV_EVENT_CLICKED, NULL);
    color_label = lv_label_create(test_screen);
    lv_obj_align(color_label, LV_ALIGN_BOTTOM_MID, 0, -18);
    show_color();
    lv_scr_load(test_screen);
}

static void try_target(lv_event_t *event)
{
    if (step >= sizeof(points) / sizeof(points[0])) {
        return;
    }
    board_touch_t sample = board_touch_status();
    if (!sample.sampled) {
        return;
    }
    int dx = sample.x - points[step].x;
    int dy = sample.y - points[step].y;
    bool hit = dx * dx + dy * dy <= TOLERANCE * TOLERANCE;
    if (hit) {
        step++;
    }
    lv_label_set_text_fmt(touch_feedback, "X %d   Y %d   |   %s %u/5\nOffset  %+d, %+d px",
                          sample.x, sample.y, hit ? "Hit" : "Miss", step, dx, dy);
    ESP_LOGI(TAG, "Touch %s: x=%d y=%d dx=%d dy=%d total=%u/5",
             hit ? "hit" : "miss", sample.x, sample.y, dx, dy, step);
    if (step == sizeof(points) / sizeof(points[0])) {
        lv_obj_add_flag(target, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_set_pos(target, points[step].x - TOLERANCE, points[step].y - TOLERANCE);
}

static void start_touch(lv_event_t *event)
{
    open_test();
    lv_obj_set_style_bg_color(test_screen, lv_color_hex(0x152538), 0);
    lv_obj_set_style_text_color(test_screen, lv_color_white(), 0);
    lv_obj_add_flag(test_screen, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(test_screen, try_target, LV_EVENT_CLICKED, NULL);

    lv_obj_t *back = add_button(test_screen, "Back", return_to_dashboard);
    lv_obj_set_size(back, 76, 36);
    lv_obj_align(back, LV_ALIGN_TOP_RIGHT, -12, 10);
    lv_obj_t *instruction = lv_label_create(test_screen);
    lv_label_set_text(instruction, "Tap target centers");
    lv_obj_align(instruction, LV_ALIGN_TOP_LEFT, 14, 20);

    target = lv_obj_create(test_screen);
    lv_obj_clear_flag(target, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(target, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(target, lv_color_hex(0x72d5fb), 0);
    lv_obj_set_style_border_width(target, 2, 0);
    lv_obj_set_style_radius(target, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_size(target, TOLERANCE * 2, TOLERANCE * 2);
    lv_obj_set_pos(target, points[0].x - TOLERANCE, points[0].y - TOLERANCE);
    lv_obj_t *center = lv_label_create(target);
    lv_label_set_text(center, "+");
    lv_obj_center(center);

    touch_feedback = lv_label_create(test_screen);
    lv_label_set_text(touch_feedback, "0/5 targets   |   18 px tolerance");
    lv_obj_align(touch_feedback, LV_ALIGN_BOTTOM_LEFT, 14, -9);
    lv_scr_load(test_screen);
}

static void brightness_changed(lv_event_t *event)
{
    lv_obj_t *slider = lv_event_get_target(event);
    lv_obj_t *caption = lv_event_get_user_data(event);
    int value = lv_slider_get_value(slider);
    if (board_set_brightness(value) == ESP_OK) {
        lv_label_set_text_fmt(caption, "Backlight   %d%% PWM", value);
    } else {
        lv_label_set_text(caption, "Backlight update failed");
    }
}

void panel_tests_add(lv_obj_t *page)
{
    add_button(page, "Display color test", start_colors);
    add_button(page, "Touch accuracy test", start_touch);
    lv_obj_t *caption = lv_label_create(page);
    lv_label_set_text(caption, "Backlight   100% PWM");
    lv_obj_t *slider = lv_slider_create(page);
    lv_obj_set_width(slider, LV_PCT(95));
    lv_slider_set_range(slider, 10, 100);
    lv_slider_set_value(slider, 100, LV_ANIM_OFF);
    lv_obj_add_event_cb(slider, brightness_changed, LV_EVENT_VALUE_CHANGED, caption);
}
