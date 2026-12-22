#include <stdlib.h>
#include <time.h>
#include "app_controller.h"
#include "esp_err.h"
#include "board.h"
#include "board_status.h"
#include "ui.h"
#include "storage.h"
#include "collection.h"

static void clear_session(app_effects_t effects, void *context)
{
    collection_cleanup(effects, context);
    ui_clear_collection(effects);
}

void app_main(void)
{
    // Both the RTC calendar and the date editor use UTC.
    ESP_ERROR_CHECK(setenv("TZ", "UTC0", 1) == 0 ? ESP_OK : ESP_ERR_NO_MEM);
    tzset();
    board_init();
    ESP_ERROR_CHECK(collection_init() ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(app_controller_init(0, clear_session, NULL) ? ESP_OK : ESP_ERR_NO_MEM);
    ui_show_diagnostics();
    ui_show_collection();
    while (true) {
        storage_sd_update();
        app_controller_update(board_touch_status().pressed);
        collection_update();
        ui_update_collection();
        board_update();
    }
}
