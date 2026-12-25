// SPDX-License-Identifier: MIT
#include "freertos/FreeRTOS.h"
#include "esp_log.h"
#include "driver/i2c_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lvgl_port.h"
#include "lvgl.h"
#include "audio.h"
#include "board.h"
#include "clock_ui.h"

static const char *TAG = "oled";
static esp_lcd_panel_io_handle_t s_io;
static esp_lcd_panel_handle_t s_panel;
static lv_disp_t *s_display;

esp_err_t oled_init(void)
{
    // Reuse the project's shared I2C master bus; do not install a second bus.
    i2c_master_bus_handle_t bus = audio_i2c_bus();
    if (!bus) {
        ESP_LOGE(TAG, "shared I2C bus is not ready");
        return ESP_ERR_INVALID_STATE;
    }

    ESP_LOGI(TAG, "Starting LVGL SSD1306 clock on SDA=GPIO%d SCL=GPIO%d",
             BOARD_I2C_SDA, BOARD_I2C_SCL);

    uint8_t address = 0;
    esp_err_t err = ESP_ERR_NOT_FOUND;
    const uint8_t candidates[] = {0x3C, 0x3D};
    for (size_t i = 0; i < sizeof(candidates); ++i) {
        err = i2c_master_probe(bus, candidates[i], 100);
        if (err == ESP_OK) {
            address = candidates[i];
            break;
        }
    }
    if (!address) {
        ESP_LOGE(TAG, "No OLED found at I2C address 0x3C or 0x3D");
        return ESP_ERR_NOT_FOUND;
    }

    esp_lcd_panel_io_i2c_config_t io_cfg = {
        .dev_addr = address,
        .scl_speed_hz = 100000,
        .control_phase_bytes = 1,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .dc_bit_offset = 6,
    };
    err = esp_lcd_new_panel_io_i2c(bus, &io_cfg, &s_io);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SSD1306 I2C panel IO setup failed: %s", esp_err_to_name(err));
        return err;
    }

    esp_lcd_panel_ssd1306_config_t ssd_cfg = {
        .height = 64,
    };
    esp_lcd_panel_dev_config_t panel_cfg = {
        .bits_per_pixel = 1,
        .reset_gpio_num = -1,
        .vendor_config = &ssd_cfg,
    };
    err = esp_lcd_new_panel_ssd1306(s_io, &panel_cfg, &s_panel);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SSD1306 panel driver setup failed: %s", esp_err_to_name(err));
        return err;
    }

    err = esp_lcd_panel_reset(s_panel);
    if (err == ESP_OK) err = esp_lcd_panel_init(s_panel);
    if (err == ESP_OK) err = esp_lcd_panel_disp_on_off(s_panel, true);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SSD1306 initialization failed: %s", esp_err_to_name(err));
        return err;
    }

    const lvgl_port_cfg_t lvgl_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    err = lvgl_port_init(&lvgl_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "LVGL port initialization failed: %s", esp_err_to_name(err));
        return err;
    }

    const lvgl_port_display_cfg_t display_cfg = {
        .io_handle = s_io,
        .panel_handle = s_panel,
        .buffer_size = 128 * 64,
        .double_buffer = true,
        .hres = 128,
        .vres = 64,
        .monochrome = true,
        .rotation = {
            .swap_xy = false,
            .mirror_x = false,
            .mirror_y = false,
        },
        .flags = {
            .sw_rotate = false,
        },
    };
    s_display = lvgl_port_add_disp(&display_cfg);
    if (!s_display) {
        ESP_LOGE(TAG, "LVGL could not register the OLED display");
        return ESP_FAIL;
    }

    if (!lvgl_port_lock(1000)) {
        ESP_LOGE(TAG, "Could not lock LVGL to create the clock screen");
        return ESP_ERR_TIMEOUT;
    }
    clock_ui_init();
    lvgl_port_unlock();

    ESP_LOGI(TAG, "LVGL clock UI started (I2C 0x%02X, 128x64)", address);
    return ESP_OK;
}
