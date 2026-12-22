#pragma once
#include "driver/i2c_master.h"

void board_status_init(i2c_master_bus_handle_t bus);

// Active-low camera enable via the shared TCA9554.
esp_err_t board_camera_power(bool enabled);
