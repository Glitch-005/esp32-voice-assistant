// SPDX-License-Identifier: MIT
// Small native SSD1306 clock for the ESP32-S3. No LVGL or external UI assets.
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "driver/i2c_master.h"
#include "settings.h"
#include "clock_ui.h"

#define OLED_WIDTH 128
#define OLED_HEIGHT 64
#define OLED_PAGES (OLED_HEIGHT / 8)
#define OLED_TIMEOUT_MS 2000

static const char *TAG = "clock";
static i2c_master_dev_handle_t s_oled;
static i2c_master_bus_handle_t s_bus;
static uint8_t s_address;
static uint8_t s_framebuffer[OLED_WIDTH * OLED_PAGES];

// 5-column, 7-row bitmap font. Characters not listed are rendered as spaces.
static const char s_glyph_chars[] = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ:-/";
static const uint8_t s_glyphs[][5] = {
    {0x00,0x00,0x00,0x00,0x00}, // space
    {0x3E,0x51,0x49,0x45,0x3E}, // 0
    {0x00,0x42,0x7F,0x40,0x00}, // 1
    {0x42,0x61,0x51,0x49,0x46}, // 2
    {0x21,0x41,0x45,0x4B,0x31}, // 3
    {0x18,0x14,0x12,0x7F,0x10}, // 4
    {0x27,0x45,0x45,0x45,0x39}, // 5
    {0x3C,0x4A,0x49,0x49,0x30}, // 6
    {0x01,0x71,0x09,0x05,0x03}, // 7
    {0x36,0x49,0x49,0x49,0x36}, // 8
    {0x06,0x49,0x49,0x29,0x1E}, // 9
    {0x7E,0x11,0x11,0x11,0x7E}, // A
    {0x7F,0x49,0x49,0x49,0x36}, // B
    {0x3E,0x41,0x41,0x41,0x22}, // C
    {0x7F,0x41,0x41,0x22,0x1C}, // D
    {0x7F,0x49,0x49,0x49,0x41}, // E
    {0x7F,0x09,0x09,0x09,0x01}, // F
    {0x3E,0x41,0x49,0x49,0x7A}, // G
    {0x7F,0x08,0x08,0x08,0x7F}, // H
    {0x00,0x41,0x7F,0x41,0x00}, // I
    {0x20,0x40,0x41,0x3F,0x01}, // J
    {0x7F,0x08,0x14,0x22,0x41}, // K
    {0x7F,0x40,0x40,0x40,0x40}, // L
    {0x7F,0x02,0x0C,0x02,0x7F}, // M
    {0x7F,0x04,0x08,0x10,0x7F}, // N
    {0x3E,0x41,0x41,0x41,0x3E}, // O
    {0x7F,0x09,0x09,0x09,0x06}, // P
    {0x3E,0x41,0x51,0x21,0x5E}, // Q
    {0x7F,0x09,0x19,0x29,0x46}, // R
    {0x46,0x49,0x49,0x49,0x31}, // S
    {0x01,0x01,0x7F,0x01,0x01}, // T
    {0x3F,0x40,0x40,0x40,0x3F}, // U
    {0x1F,0x20,0x40,0x20,0x1F}, // V
    {0x3F,0x40,0x38,0x40,0x3F}, // W
    {0x63,0x14,0x08,0x14,0x63}, // X
    {0x07,0x08,0x70,0x08,0x07}, // Y
    {0x61,0x51,0x49,0x45,0x43}, // Z
    {0x00,0x36,0x36,0x00,0x00}, // :
    {0x08,0x08,0x08,0x08,0x08}, // -
    {0x20,0x10,0x08,0x04,0x02}, // /
};

static void pixel(int x, int y)
{
    if (x < 0 || x >= OLED_WIDTH || y < 0 || y >= OLED_HEIGHT) return;
    s_framebuffer[(y >> 3) * OLED_WIDTH + x] |= (uint8_t)(1U << (y & 7));
}

static void draw_char(int x, int y, char ch, int scale)
{
    const uint8_t *glyph = s_glyphs[0];
    for (size_t i = 0; i < sizeof(s_glyph_chars) - 1; ++i) {
        if (s_glyph_chars[i] == ch) {
            glyph = s_glyphs[i];
            break;
        }
    }
    for (int col = 0; col < 5; ++col) {
        for (int row = 0; row < 7; ++row) {
            if (glyph[col] & (1U << row)) {
                for (int dx = 0; dx < scale; ++dx)
                    for (int dy = 0; dy < scale; ++dy)
                        pixel(x + col * scale + dx, y + row * scale + dy);
            }
        }
    }
}

static void draw_text(int x, int y, const char *text, int scale)
{
    while (*text) {
        draw_char(x, y, *text++, scale);
        x += 6 * scale;
    }
}

static void draw_centered(int y, const char *text, int scale)
{
    int width = (int)strlen(text) * 6 * scale - scale;
    draw_text((OLED_WIDTH - width) / 2, y, text, scale);
}

static esp_err_t send_commands(const uint8_t *commands, size_t length)
{
    uint8_t packet[32];
    if (length > sizeof(packet) - 1) return ESP_ERR_INVALID_SIZE;
    packet[0] = 0x00;
    memcpy(packet + 1, commands, length);
    return i2c_master_transmit(s_oled, packet, length + 1, OLED_TIMEOUT_MS);
}

static esp_err_t flush_display(void)
{
    uint8_t packet[OLED_WIDTH + 1];
    packet[0] = 0x40;
    for (int page = 0; page < OLED_PAGES; ++page) {
        const uint8_t address[] = {
            (uint8_t)(0xB0 | page), 0x00, 0x10
        };
        esp_err_t err = send_commands(address, sizeof(address));
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "page %d address command failed: %s", page, esp_err_to_name(err));
            return err;
        }
        memcpy(packet + 1, &s_framebuffer[page * OLED_WIDTH], OLED_WIDTH);
        err = i2c_master_transmit(s_oled, packet, sizeof(packet), OLED_TIMEOUT_MS);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "page %d data transfer failed: %s", page, esp_err_to_name(err));
            return err;
        }
    }
    return ESP_OK;
}

static esp_err_t recover_display_bus(void)
{
    ESP_LOGW(TAG, "recovering I2C bus after OLED transfer failure");
    esp_err_t err = i2c_master_bus_reset(s_bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2C bus reset failed: %s", esp_err_to_name(err));
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(20));

    const uint8_t init_sequence[] = {
        0xAE, 0xD5, 0x80, 0xA8, 0x3F, 0xD3, 0x00, 0x40,
        0x8D, 0x14, 0x20, 0x02, 0xA1, 0xC8, 0xDA, 0x12,
        0x81, 0x7F, 0xD9, 0xF1, 0xDB, 0x40, 0xA4, 0xA6, 0xAF
    };
    err = send_commands(init_sequence, sizeof(init_sequence));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SSD1306 reinitialization failed: %s", esp_err_to_name(err));
        return err;
    }
    return ESP_OK;
}

static void render_clock(void)
{
    memset(s_framebuffer, 0, sizeof(s_framebuffer));

    time_t now = time(NULL);
    struct tm local = {0};
    if (now <= 1600000000 || localtime_r(&now, &local) == NULL) {
        draw_centered(28, "WAITING FOR TIME", 1);
        esp_err_t err = flush_display();
        if (err != ESP_OK && recover_display_bus() == ESP_OK) {
            err = flush_display();
        }
        if (err != ESP_OK) ESP_LOGW(TAG, "waiting-screen refresh failed: %s", esp_err_to_name(err));
        return;
    }

    int hour = local.tm_hour;
    if (!settings_get_24_hour_clock()) {
        hour %= 12;
        if (hour == 0) hour = 12;
    }

    char time_text[9];
    snprintf(time_text, sizeof(time_text), "%02d:%02d:%02d",
             hour, local.tm_min, local.tm_sec);
    draw_centered(17, time_text, 2);

    static const char *days[] = {"SUN","MON","TUE","WED","THU","FRI","SAT"};
    static const char *months[] = {
        "JAN","FEB","MAR","APR","MAY","JUN",
        "JUL","AUG","SEP","OCT","NOV","DEC"
    };
    char date_text[24];
    if (!settings_get_24_hour_clock()) {
        snprintf(date_text, sizeof(date_text), "%s %02d %s %04d %s",
                 days[local.tm_wday], local.tm_mday, months[local.tm_mon],
                 local.tm_year + 1900, local.tm_hour < 12 ? "AM" : "PM");
    } else {
        snprintf(date_text, sizeof(date_text), "%s %02d %s %04d",
                 days[local.tm_wday], local.tm_mday, months[local.tm_mon],
                 local.tm_year + 1900);
    }

    // Thin divider and a centered date line under the large digital time.
    for (int x = 12; x < 116; ++x) pixel(x, 43);
    draw_centered(51, date_text, 1);

    esp_err_t err = flush_display();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "OLED refresh failed: %s", esp_err_to_name(err));
        if (recover_display_bus() == ESP_OK) {
            err = flush_display();
            if (err == ESP_OK) ESP_LOGI(TAG, "OLED display recovered");
            else ESP_LOGW(TAG, "OLED retry failed: %s", esp_err_to_name(err));
        }
    }
}

static void clock_task(void *arg)
{
    (void)arg;
    for (;;) {
        render_clock();
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

esp_err_t clock_ui_init(i2c_master_bus_handle_t bus, uint8_t address)
{
    s_bus = bus;
    s_address = address;
    const i2c_device_config_t device_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = address,
        .scl_speed_hz = 50000,
    };
    esp_err_t err = i2c_master_bus_add_device(bus, &device_cfg, &s_oled);
    if (err != ESP_OK) return err;

    // SSD1306 initialization: horizontal addressing, normal display, 128x64.
    const uint8_t init_sequence[] = {
        0xAE,       // display off
        0xD5, 0x80, // display clock
        0xA8, 0x3F, // multiplex ratio
        0xD3, 0x00, // display offset
        0x40,       // start line
        0x8D, 0x14, // charge pump
        0x20, 0x02, // page addressing mode
        0xA1,       // segment remap
        0xC8,       // COM scan direction
        0xDA, 0x12, // COM pins
        0x81, 0x7F, // contrast
        0xD9, 0xF1, // pre-charge
        0xDB, 0x40, // VCOMH
        0xA4,       // display follows RAM
        0xA6,       // normal (not inverted)
        0xAF        // display on
    };
    err = send_commands(init_sequence, sizeof(init_sequence));
    if (err != ESP_OK) return err;

    memset(s_framebuffer, 0, sizeof(s_framebuffer));
    err = flush_display();
    if (err != ESP_OK) return err;

    if (xTaskCreate(clock_task, "oled_clock", 4096, NULL, 2, NULL) != pdPASS)
        return ESP_ERR_NO_MEM;
    ESP_LOGI(TAG, "Own SSD1306 clock renderer running (128x64, 1 Hz)");
    return ESP_OK;
}
