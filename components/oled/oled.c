// SPDX-License-Identifier: MIT
#include "esp_log.h"
#include "driver/i2c_master.h"
#include "board.h"
#include "clock_ui.h"

static const char *TAG = "oled";
static i2c_master_bus_handle_t s_oled_bus;

esp_err_t oled_init(void)
{
    // Keep the display on its own I2C controller. The voice/audio subsystem
    // uses I2C_NUM_0; isolating the OLED prevents bus recovery or other
    // peripherals from disrupting the display.
    const i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_1,
        .sda_io_num = BOARD_I2C_SDA,
        .scl_io_num = BOARD_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    esp_err_t err = i2c_new_master_bus(&bus_cfg, &s_oled_bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OLED I2C controller init failed: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "Checking SSD1306 on dedicated I2C_NUM_1 SDA=GPIO%d SCL=GPIO%d",
             BOARD_I2C_SDA, BOARD_I2C_SCL);

    const uint8_t candidates[] = {0x3C, 0x3D};
    uint8_t address = 0;
    for (size_t i = 0; i < sizeof(candidates); ++i) {
        if (i2c_master_probe(s_oled_bus, candidates[i], 100) == ESP_OK) {
            address = candidates[i];
            break;
        }
    }
    if (!address) {
        ESP_LOGE(TAG, "No OLED found at I2C address 0x3C or 0x3D");
        return ESP_ERR_NOT_FOUND;
    }

    err = clock_ui_init(s_oled_bus, address);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Clock initialization failed: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "Custom SSD1306 clock started at I2C 0x%02X", address);
    return ESP_OK;
}
