// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>
#include "esp_err.h"
#include "driver/i2c_master.h"

esp_err_t clock_ui_init(i2c_master_bus_handle_t bus, uint8_t address);
