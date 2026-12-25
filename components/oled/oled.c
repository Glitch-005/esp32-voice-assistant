// SPDX-License-Identifier: MIT
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "audio.h"
#include "board.h"
#include "settings.h"

static const char *TAG = "oled";
static i2c_master_dev_handle_t s_dev;
static uint8_t s_fb[1024];

static const uint8_t font[15][5] = {
    {0x3e,0x51,0x49,0x45,0x3e}, {0x00,0x42,0x7f,0x40,0x00},
    {0x42,0x61,0x51,0x49,0x46}, {0x21,0x41,0x45,0x4b,0x31},
    {0x18,0x14,0x12,0x7f,0x10}, {0x27,0x45,0x45,0x45,0x39},
    {0x3c,0x4a,0x49,0x49,0x30}, {0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36}, {0x06,0x49,0x49,0x29,0x1e},
    {0x00,0x36,0x36,0x00,0x00}, {0x08,0x14,0x22,0x41,0x00},
    {0x7e,0x11,0x11,0x11,0x7e}, {0x7f,0x09,0x09,0x09,0x06},
    {0x7f,0x02,0x0c,0x02,0x7f}
};

static int glyph_index(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c == ':') return 10;
    if (c == '/') return 11;
    if (c == 'A') return 12;
    if (c == 'P') return 13;
    if (c == 'M') return 14;
    return -1;
}

static void pixel(int x, int y, bool on)
{
    if (x < 0 || x >= 128 || y < 0 || y >= 64) return;
    uint8_t mask = (uint8_t)(1u << (y & 7));
    if (on) s_fb[(y / 8) * 128 + x] |= mask;
    else s_fb[(y / 8) * 128 + x] &= (uint8_t)~mask;
}

static int draw_char(char c, int x, int y, int scale)
{
    int gi = glyph_index(c);
    if (gi < 0) return 4 * scale;
    for (int col = 0; col < 5; col++) {
        for (int row = 0; row < 7; row++) {
            bool on = (font[gi][col] & (1u << row)) != 0;
            if (!on) continue;
            for (int dx = 0; dx < scale; dx++)
                for (int dy = 0; dy < scale; dy++)
                    pixel(x + col * scale + dx, y + row * scale + dy, true);
        }
    }
    return 6 * scale;
}

static void draw_text(const char *s, int x, int y, int scale)
{
    while (*s) x += draw_char(*s++, x, y, scale);
}

static esp_err_t command(uint8_t cmd)
{
    uint8_t data[2] = {0x00, cmd};
    return i2c_master_transmit(s_dev, data, sizeof(data), 100);
}

static esp_err_t flush(void)
{
    // Keep the SSD1306 in horizontal addressing mode and send one page per
    // I2C transaction. A single 1025-byte transaction can exceed practical
    // controller/driver limits on some modules and was followed by I2C timeout
    // and a FreeRTOS queue assertion on this board.
    const uint8_t window[] = {
        0x00,              // command stream
        0x21, 0x00, 0x7F,  // columns 0..127
        0x22, 0x00, 0x07   // pages 0..7
    };
    esp_err_t err = i2c_master_transmit(s_dev, window, sizeof(window), 250);
    if (err != ESP_OK) return err;

    uint8_t packet[1 + 128];
    packet[0] = 0x40; // display data
    for (size_t page = 0; page < 8; ++page) {
        memcpy(packet + 1, s_fb + page * 128, 128);
        err = i2c_master_transmit(s_dev, packet, sizeof(packet), 250);
        if (err != ESP_OK) return err;
    }
    return ESP_OK;
}

static void render_clock(void)
{
    memset(s_fb, 0, sizeof(s_fb));
    time_t now = time(NULL);
    struct tm tm_now = {0};
    char time_text[8] = "--:--";
    char date_text[12] = "--/--/--";
    char ampm[3] = "";
    if (now > 1600000000 && localtime_r(&now, &tm_now)) {
        if (settings_get_24_hour_clock()) {
            snprintf(time_text, sizeof(time_text), "%02d:%02d", tm_now.tm_hour, tm_now.tm_min);
        } else {
            int hour = tm_now.tm_hour % 12;
            if (hour == 0) hour = 12;
            snprintf(time_text, sizeof(time_text), "%d:%02d", hour, tm_now.tm_min);
            ampm[0] = tm_now.tm_hour < 12 ? 'A' : 'P';
            ampm[1] = 'M'; ampm[2] = 0;
        }
        snprintf(date_text, sizeof(date_text), "%02d/%02d/%02d",
                 tm_now.tm_mday, tm_now.tm_mon + 1, (tm_now.tm_year + 1900) % 100);
    }
    int width = (int)strlen(time_text) * 18 - 3;
    int x = (128 - width) / 2;
    draw_text(time_text, x, 16, 3);
    if (ampm[0]) draw_text(ampm, 105, 13, 1);
    int date_width = (int)strlen(date_text) * 6;
    draw_text(date_text, (128 - date_width) / 2, 48, 1);
}

static void oled_task(void *arg)
{
    (void)arg;
    for (;;) {
        render_clock();
        esp_err_t err = flush();
        if (err != ESP_OK) ESP_LOGW(TAG, "display update failed: %s", esp_err_to_name(err));
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

esp_err_t oled_init(void)
{
    // Reuse the one shared I2C master bus; never install bus 0 twice.
    i2c_master_bus_handle_t bus = audio_i2c_bus();
    if (!bus) return ESP_ERR_INVALID_STATE;

    ESP_LOGI(TAG, "OLED I2C pins: SDA=GPIO%d, SCL=GPIO%d", BOARD_I2C_SDA, BOARD_I2C_SCL);

    // Scan the complete standard 7-bit I2C address range before initialization.
    bool found_any = false;
    bool found_oled_address = false;
    static const uint8_t addresses[] = { 0x3C, 0x3D };
    for (uint8_t address = 0x08; address <= 0x77; ++address) {
        esp_err_t probe = i2c_master_probe(bus, address, 100);
        if (probe == ESP_OK) {
            ESP_LOGI(TAG, "I2C device ACK at 0x%02X", address);
            found_any = true;
            if (address == 0x3C || address == 0x3D) found_oled_address = true;
        }
    }
    if (!found_any) {
        ESP_LOGE(TAG, "I2C scan found no responding devices (SDA=GPIO%d, SCL=GPIO%d); check wiring",
                 BOARD_I2C_SDA, BOARD_I2C_SCL);
        return ESP_ERR_NOT_FOUND;
    }
    if (!found_oled_address) {
        ESP_LOGE(TAG, "I2C devices responded, but none at OLED addresses 0x3C/0x3D");
        return ESP_ERR_NOT_FOUND;
    }

    esp_err_t last_err = ESP_ERR_NOT_FOUND;
    const uint8_t init[] = {
        0x00, 0xAE, 0xD5, 0x80, 0xA8, 0x3F, 0xD3, 0x00,
        0x40, 0x8D, 0x14, 0x20, 0x00, 0xA1, 0xC8, 0xDA,
        0x12, 0x81, 0x7F, 0xD9, 0xF1, 0xDB, 0x40, 0xA4,
        0xA6, 0xAF
    };

    for (size_t i = 0; i < sizeof(addresses); ++i) {
        uint8_t address = addresses[i];
        esp_err_t probe = i2c_master_probe(bus, address, 100);
        if (probe != ESP_OK) {
            ESP_LOGW(TAG, "no I2C device at 0x%02X (%s)",
                     address, esp_err_to_name(probe));
            last_err = probe;
            continue;
        }

        i2c_device_config_t dev_cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = address,
            .scl_speed_hz = 100000,
        };
        esp_err_t err = i2c_master_bus_add_device(bus, &dev_cfg, &s_dev);
        if (err != ESP_OK) return err;

        err = i2c_master_transmit(s_dev, init, sizeof(init), 250);
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "SSD1306 clock started on I2C address 0x%02X", address);
            if (xTaskCreatePinnedToCoreWithCaps(oled_task, "oled_clock", 3072, NULL, 3, NULL, 0,
                                                MALLOC_CAP_SPIRAM) != pdPASS) {
                i2c_master_bus_rm_device(s_dev);
                s_dev = NULL;
                return ESP_ERR_NO_MEM;
            }
            return ESP_OK;
        }

        ESP_LOGW(TAG, "OLED at 0x%02X acknowledged but initialization failed: %s",
                 address, esp_err_to_name(err));
        i2c_master_bus_rm_device(s_dev);
        s_dev = NULL;
        last_err = err;
    }

    ESP_LOGE(TAG, "no working SSD1306 display found at 0x3C or 0x3D; check SDA=GPIO%d, SCL=GPIO%d",
             BOARD_I2C_SDA, BOARD_I2C_SCL);
    return last_err;
}
