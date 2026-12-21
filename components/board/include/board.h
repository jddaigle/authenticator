#pragma once
#include "driver/sdmmc_host.h"

void board_init(void);
void board_update(void);
sdmmc_slot_config_t board_sd_slot(void);
