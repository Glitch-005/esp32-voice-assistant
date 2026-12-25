// SPDX-License-Identifier: MIT
#include "esp_log.h"
#include "driver/i2c_master.h"
#include "board.h"
#include "audio.h"
#include "clock_ui.h"

static const char *TAG = "oled";

esp_err_t oled_init(void)
{
    // The ESP32-S3 has one physical SDA/SCL pair here. Use the existing
    // I2C_NUM_0 bus created by audio_i2c_init(); do not create a second
    // controller on the same GPIO8/GPIO9 wires.
    i2c_master_bus_handle_t bus = audio_i2c_bus();
    if (!bus) {
        ESP_LOGE(TAG, "Shared I2C bus is not initialized");
        return ESP_ERR_INVALID_STATE;
    }

    ESP_LOGI(TAG, "Checking SSD1306 on shared I2C_NUM_0 SDA=GPIO%d SCL=GPIO%d",
             BOARD_I2C_SDA, BOARD_I2C_SCL);

    const uint8_t candidates[] = {0x3C, 0x3D};
    uint8_t address = 0;
    for (size_t i = 0; i < sizeof(candidates); ++i) {
        if (i2c_master_probe(bus, candidates[i], 100) == ESP_OK) {
            address = candidates[i];
            break;
        }
    }
    if (!address) {
        ESP_LOGE(TAG, "No OLED found at I2C address 0x3C or 0x3D");
        return ESP_ERR_NOT_FOUND;
    }

    esp_err_t err = clock_ui_init(bus, address);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Clock initialization failed: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "Custom SSD1306 clock started at I2C 0x%02X", address);
    return ESP_OK;
}
