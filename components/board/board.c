#include <string.h>
#include "board.h"
#include "board_display.h"
#include "board_internal.h"
#include "board_status.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "driver/ledc.h"
#include "esp_heap_caps.h"
#include "esp_io_expander_tca9554.h"
#include "esp_lcd_axs15231b.h"
#include "esp_lcd_panel_ops.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lvgl.h"
#include "panel_init.h"

enum { BACKLIGHT = GPIO_NUM_6 };
#define STRIP_BYTES (BOARD_PANEL_WIDTH * BOARD_PANEL_STRIP_ROWS * sizeof(uint16_t))
_Static_assert(BOARD_PANEL_HEIGHT % BOARD_PANEL_STRIP_ROWS == 0 && sizeof(lv_color_t) == 2,
               "Expected whole RGB565 strips");

static i2c_master_dev_handle_t touch;
static esp_io_expander_handle_t expander;
static esp_lcd_panel_handle_t panel;
static SemaphoreHandle_t done;
static uint16_t *strip;
static board_touch_t touch_status;

sdmmc_slot_config_t board_sd_slot(void)
{
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    // The socket switch (pin 9) is not routed on either Type B schematic.
    // Pin 2 is DAT3/SD_CS and is not a mechanical card-detect line.
    slot.cd = SDMMC_SLOT_NO_CD;
    slot.wp = SDMMC_SLOT_NO_WP;
    slot.width = 1;
    slot.clk = GPIO_NUM_11;
    slot.cmd = GPIO_NUM_10;
    slot.d0 = GPIO_NUM_9;
    // D3 (SD_CS) is on EXIO3, not a host GPIO. Only D0 is wired for SDMMC.
    slot.d1 = slot.d2 = slot.d3 = GPIO_NUM_NC;
    slot.d4 = slot.d5 = slot.d6 = slot.d7 = GPIO_NUM_NC;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    return slot;
}

static void init_i2c(void)
{
    i2c_master_bus_handle_t bus;
    const i2c_master_bus_config_t config = {
        .i2c_port = I2C_NUM_0, .sda_io_num = GPIO_NUM_8, .scl_io_num = GPIO_NUM_7,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_ERROR_CHECK(i2c_new_master_bus(&config, &bus));
    ESP_ERROR_CHECK(esp_io_expander_new_i2c_tca9554(bus,
                    ESP_IO_EXPANDER_I2C_TCA9554_ADDRESS_000, &expander));
    // EXIO0 is the camera's active-high PWDN on both Type B schematics.
    // Keep it in power-down outside a camera worker session.
    ESP_ERROR_CHECK(esp_io_expander_set_dir(expander, IO_EXPANDER_PIN_NUM_0, IO_EXPANDER_OUTPUT));
    ESP_ERROR_CHECK(esp_io_expander_set_level(expander, IO_EXPANDER_PIN_NUM_0, 1));
    const uint32_t reset = IO_EXPANDER_PIN_NUM_1;
    ESP_ERROR_CHECK(esp_io_expander_set_dir(expander, reset, IO_EXPANDER_OUTPUT));
    ESP_ERROR_CHECK(esp_io_expander_set_level(expander, reset, 0));
    vTaskDelay(pdMS_TO_TICKS(100));
    ESP_ERROR_CHECK(esp_io_expander_set_level(expander, reset, 1));
    vTaskDelay(pdMS_TO_TICKS(200));

    const i2c_device_config_t device = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = 0x3b, .scl_speed_hz = 400000,
    };
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &device, &touch));
    board_status_init(bus);
}

esp_err_t board_camera_power(bool enabled)
{
    return esp_io_expander_set_level(expander, IO_EXPANDER_PIN_NUM_0, enabled ? 0 : 1);
}

static void read_touch(lv_indev_drv_t *driver, lv_indev_data_t *data)
{
    // Waveshare's two-contact AXS15231B report. LVGL uses the first contact.
    static const uint8_t request[] = {0xb5, 0xab, 0xa5, 0x5a, 0, 0, 0, 14, 0, 0, 0};
    uint8_t report[14];
    static lv_point_t last;
    static board_touch_filter_t filter;
    bool contact = false;
    if (i2c_master_transmit_receive(touch, request, sizeof(request), report,
                                    sizeof(report), 50) == ESP_OK &&
        report[0] != 0xff && report[1] >= 1 && report[1] <= 2) {
        int raw_x = ((report[2] & 15) << 8) | report[3];
        int raw_y = ((report[4] & 15) << 8) | report[5];
        int x, y;
        if (board_landscape_touch(raw_x, raw_y, &x, &y)) {
            last = (lv_point_t){x, y};
            touch_status.x = x;
            touch_status.y = y;
            touch_status.sampled = true;
            contact = true;
        }
    }
    touch_status.pressed = board_touch_filter_update(&filter, contact);
    data->point = last;
    data->state = touch_status.pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static bool transfer_done(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *event,
                          void *ctx)
{
    BaseType_t wake = pdFALSE;
    xSemaphoreGiveFromISR(done, &wake);
    return wake == pdTRUE;
}

static void flush(lv_disp_drv_t *driver, const lv_area_t *area, lv_color_t *pixels)
{
    // AXS15231B starts RAMWR at row zero and continues with RAMWRC.
    for (unsigned y = 0; y < BOARD_PANEL_HEIGHT; y += BOARD_PANEL_STRIP_ROWS) {
        board_landscape_strip((const uint16_t *)pixels, strip, y);
        ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(panel, 0, y, BOARD_PANEL_WIDTH,
                                                 y + BOARD_PANEL_STRIP_ROWS, strip));
        if (xSemaphoreTake(done, pdMS_TO_TICKS(500)) != pdTRUE) {
            ESP_ERROR_CHECK(ESP_ERR_TIMEOUT);
        }
    }
    lv_disp_flush_ready(driver);
}

static void init_panel(void)
{
    const spi_bus_config_t bus = AXS15231B_PANEL_BUS_QSPI_CONFIG(
        GPIO_NUM_5, GPIO_NUM_1, GPIO_NUM_2, GPIO_NUM_3, GPIO_NUM_4, STRIP_BYTES);
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));
    esp_lcd_panel_io_handle_t io;
    const esp_lcd_panel_io_spi_config_t spi =
        AXS15231B_PANEL_IO_QSPI_CONFIG(GPIO_NUM_12, transfer_done, NULL);
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(SPI2_HOST, &spi, &io));
    axs15231b_vendor_config_t vendor = {
        .flags.use_qspi_interface = true,
        .init_cmds = lcd_init_cmds,
        .init_cmds_size = sizeof(lcd_init_cmds) / sizeof(lcd_init_cmds[0]),
    };
    const esp_lcd_panel_dev_config_t config = {
        .reset_gpio_num = GPIO_NUM_NC, .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16, .vendor_config = &vendor,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_axs15231b(io, &config, &panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
    // Driver 1.0.1~1 interprets this argument as "off". False sends DISPON.
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, false));
}

board_touch_t board_touch_status(void)
{
    return touch_status;
}

esp_err_t board_set_brightness(unsigned percent)
{
    if (percent > 100) {
        return ESP_ERR_INVALID_ARG;
    }
    // Startup and the LVGL slider both run on the main task.
    esp_err_t err = ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, percent * 1023 / 100);
    if (err != ESP_OK) {
        return err;
    }
    return ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

static void init_backlight(void)
{
    const ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE, .timer_num = LEDC_TIMER_0,
        .duty_resolution = LEDC_TIMER_10_BIT, .freq_hz = 5000, .clk_cfg = LEDC_AUTO_CLK,
    };
    const ledc_channel_config_t channel = {
        .gpio_num = BACKLIGHT, .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0, .timer_sel = LEDC_TIMER_0,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&timer));
    ESP_ERROR_CHECK(ledc_channel_config(&channel));
}

void board_init(void)
{
    ESP_ERROR_CHECK(gpio_set_direction(BACKLIGHT, GPIO_MODE_OUTPUT));
    ESP_ERROR_CHECK(gpio_set_level(BACKLIGHT, 0));
    init_backlight();
    init_i2c();
    done = xSemaphoreCreateBinary();
    strip = heap_caps_malloc(STRIP_BYTES, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    lv_color_t *frame = heap_caps_malloc(BOARD_DISPLAY_WIDTH * BOARD_DISPLAY_HEIGHT * sizeof(*frame), MALLOC_CAP_SPIRAM);
    ESP_ERROR_CHECK(done && strip && frame ? ESP_OK : ESP_ERR_NO_MEM);
    init_panel();

    lv_init();
    static lv_disp_draw_buf_t buffer;
    static lv_disp_drv_t display;
    lv_disp_draw_buf_init(&buffer, frame, NULL, BOARD_DISPLAY_WIDTH * BOARD_DISPLAY_HEIGHT);
    lv_disp_drv_init(&display);
    display.hor_res = BOARD_DISPLAY_WIDTH;
    display.ver_res = BOARD_DISPLAY_HEIGHT;
    display.full_refresh = 1;
    display.draw_buf = &buffer;
    display.flush_cb = flush;
    ESP_ERROR_CHECK(lv_disp_drv_register(&display) ? ESP_OK : ESP_ERR_NO_MEM);

    static lv_indev_drv_t input;
    lv_indev_drv_init(&input);
    input.type = LV_INDEV_TYPE_POINTER;
    input.read_cb = read_touch;
    ESP_ERROR_CHECK(lv_indev_drv_register(&input) ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(board_set_brightness(100));
}

void board_update(void)
{
    static uint32_t previous;
    uint32_t now = esp_timer_get_time() / 1000;
    lv_tick_inc(now - previous);
    previous = now;
    lv_timer_handler();
    vTaskDelay(1);
}
