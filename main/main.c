#include <stdlib.h>
#include <time.h>
#include "app_controller.h"
#include "esp_err.h"
#include "board.h"
#include "board_status.h"
#include "ui.h"
#include "storage.h"

void app_main(void)
{
    // Both the RTC calendar and the date editor use UTC.
    ESP_ERROR_CHECK(setenv("TZ", "UTC0", 1) == 0 ? ESP_OK : ESP_ERR_NO_MEM);
    tzset();
    board_init();
    ESP_ERROR_CHECK(app_controller_init(0, NULL, NULL) ? ESP_OK : ESP_ERR_NO_MEM);
    ui_show_diagnostics();
    while (true) {
        storage_sd_update();
        app_controller_update(board_touch_status().pressed);
        board_update();
    }
}
