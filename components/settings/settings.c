// SPDX-License-Identifier: MIT
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "nvs.h"
#include "esp_log.h"
#include "sdkconfig.h"
#include "settings.h"

static const char *TAG = "settings";
#define NS "va"

static char s_tz[SETTINGS_TZ_MAX];
static char s_name[SETTINGS_NAME_MAX];
static char s_key[SETTINGS_API_KEY_MAX];
static bool s_spoken = true;
static bool s_24_hour_clock = true;

static esp_err_t save_u8(const char *key, uint8_t v);
static char s_model[SETTINGS_MODEL_MAX];
static char s_voice[SETTINGS_VOICE_MAX];
static char s_location[SETTINGS_LOCATION_MAX];
static char s_style[SETTINGS_STYLE_MAX];
static int s_quiet_from = 22, s_quiet_to = 7;
static char s_ics[3][SETTINGS_ICS_MAX];
static char s_lang[8];
static char s_conversation_language[16];
static char s_wake_word[12];
static bool s_fahrenheit, s_search = true, s_saver = true, s_open_wifi = true, s_quiet = true, s_transcripts = true, s_barge = true, s_proactive = true;

static void load(nvs_handle_t h, const char *key, char *buf, size_t len, const char *fallback)
{
    size_t n = len;
    if (nvs_get_str(h, key, buf, &n) != ESP_OK) {
        strlcpy(buf, fallback, len);
    }
}

esp_err_t settings_init(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    load(h, "tz", s_tz, sizeof(s_tz), CONFIG_VA_TIMEZONE);
    load(h, "name", s_name, sizeof(s_name), "Jarvis");
    load(h, "api_key", s_key, sizeof(s_key), CONFIG_VA_GEMINI_API_KEY);
    load(h, "model", s_model, sizeof(s_model), CONFIG_VA_GEMINI_MODEL);
    load(h, "voice", s_voice, sizeof(s_voice), CONFIG_VA_VOICE_NAME);
    load(h, "location", s_location, sizeof(s_location), "");
    load(h, "style", s_style, sizeof(s_style), "");
    load(h, "lang", s_lang, sizeof(s_lang), "");
    load(h, "conv_lang", s_conversation_language, sizeof(s_conversation_language), "en");
    load(h, "wake_word", s_wake_word, sizeof(s_wake_word), "jarvis");
    if (strcmp(s_wake_word, "jarvis") != 0 && strcmp(s_wake_word, "alexa") != 0 && strcmp(s_wake_word, "hiesp") != 0)
        strlcpy(s_wake_word, "jarvis", sizeof(s_wake_word));
    load(h, "ics0", s_ics[0], sizeof(s_ics[0]), "");
    load(h, "ics1", s_ics[1], sizeof(s_ics[1]), "");
    load(h, "ics2", s_ics[2], sizeof(s_ics[2]), "");
    // Fahrenheit by default for US time zones, Celsius elsewhere.
    static const char *const US_TZ[] = { "EST", "CST", "MST", "PST", "AKST", "HST" };
    uint8_t f = 0;
    for (size_t i = 0; i < sizeof(US_TZ) / sizeof(US_TZ[0]); i++) {
        if (strncmp(s_tz, US_TZ[i], strlen(US_TZ[i])) == 0) f = 1;
    }
    nvs_get_u8(h, "fahrenheit", &f);
    s_fahrenheit = f != 0;
    uint8_t search = 1;
    nvs_get_u8(h, "search", &search);
    s_search = search != 0;
    uint8_t barge = 1, proactive = 1;
    nvs_get_u8(h, "barge", &barge);
    nvs_get_u8(h, "proactive", &proactive);
    s_barge = barge != 0;
    s_proactive = proactive != 0;
    uint8_t saver = 1;
    nvs_get_u8(h, "saver", &saver);
    s_saver = saver != 0;
    uint8_t transcripts = 1;
    nvs_get_u8(h, "transcripts", &transcripts);
    s_transcripts = transcripts != 0;
    uint8_t quiet = 1, qf = 22, qt = 7;
    nvs_get_u8(h, "quiet", &quiet);
    nvs_get_u8(h, "quiet_from", &qf);
    nvs_get_u8(h, "quiet_to", &qt);
    s_quiet = quiet != 0;
    s_quiet_from = qf < 24 ? qf : 22;
    s_quiet_to = qt < 24 ? qt : 7;
    uint8_t open_wifi = 1;
    nvs_get_u8(h, "open_wifi", &open_wifi);
    s_open_wifi = open_wifi != 0;
    uint8_t spoken = 1;
    nvs_get_u8(h, "spoken", &spoken);
    s_spoken = spoken != 0;
    uint8_t clock_24h = 1;
    nvs_get_u8(h, "clock_24h", &clock_24h);
    s_24_hour_clock = clock_24h != 0;
    nvs_close(h);
    ESP_LOGI(TAG, "tz=%s name=%s api_key=%s", s_tz, s_name, s_key[0] ? "set" : "missing");
    return ESP_OK;
}

static esp_err_t save(const char *key, const char *value, char *cache, size_t len)
{
    if (strlen(value) >= len) {
        return ESP_ERR_INVALID_SIZE;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_str(h, key, value);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err == ESP_OK) {
        strlcpy(cache, value, len);
    }
    return err;
}

const char *settings_get_tz(void)   { return s_tz; }
bool settings_get_24_hour_clock(void) { return s_24_hour_clock; }
esp_err_t settings_set_24_hour_clock(bool use_24_hour)
{
    esp_err_t err = save_u8("clock_24h", use_24_hour ? 1 : 0);
    if (err == ESP_OK) s_24_hour_clock = use_24_hour;
    return err;
}
const char *settings_get_name(void) { return s_name; }
bool settings_has_api_key(void)     { return s_key[0] != 0; }

esp_err_t settings_get_api_key(char *buf, size_t len)
{
    if (!s_key[0]) {
        return ESP_ERR_NOT_FOUND;
    }
    strlcpy(buf, s_key, len);
    return ESP_OK;
}

void settings_api_key_hint(char *buf, size_t len)
{
    size_t n = strlen(s_key);
    strlcpy(buf, n >= 4 ? s_key + n - 4 : "", len);
}

esp_err_t settings_set_tz(const char *tz)     { return save("tz", tz, s_tz, sizeof(s_tz)); }
esp_err_t settings_set_name(const char *name) { return save("name", name, s_name, sizeof(s_name)); }
esp_err_t settings_set_api_key(const char *k) { return save("api_key", k, s_key, sizeof(s_key)); }

bool settings_get_spoken_status(void) { return s_spoken; }

esp_err_t settings_set_spoken_status(bool on)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_u8(h, "spoken", on ? 1 : 0);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err == ESP_OK) s_spoken = on;
    return err;
}

const char *settings_get_model(void) { return s_model; }
const char *settings_get_voice(void) { return s_voice; }
esp_err_t settings_set_model(const char *m) { return save("model", m, s_model, sizeof(s_model)); }
esp_err_t settings_set_voice(const char *v) { return save("voice", v, s_voice, sizeof(s_voice)); }

static esp_err_t save_u8(const char *key, uint8_t v)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_u8(h, key, v);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

const char *settings_get_location(void) { return s_location; }
const char *settings_get_style(void) { return s_style; }
esp_err_t settings_set_style(const char *v) { return save("style", v, s_style, sizeof(s_style)); }
const char *settings_get_language(void) { return s_lang; }
esp_err_t settings_set_language(const char *v)
{
    static const char *const ok[] = { "", "en-GB", "en-AU", "en-IN", "en-US" };
    for (size_t i = 0; i < sizeof(ok) / sizeof(ok[0]); i++) {
        if (strcmp(v, ok[i]) == 0) return save("lang", v, s_lang, sizeof(s_lang));
    }
    return ESP_ERR_INVALID_ARG;
}

const char *settings_get_conversation_language(void) { return s_conversation_language; }
esp_err_t settings_set_conversation_language(const char *language)
{
    static const char *const ok[] = { "en", "ar-fusha", "ar-egyptian" };
    for (size_t i = 0; i < sizeof(ok) / sizeof(ok[0]); i++) {
        if (strcmp(language, ok[i]) == 0)
            return save("conv_lang", language, s_conversation_language, sizeof(s_conversation_language));
    }
    return ESP_ERR_INVALID_ARG;
}

const char *settings_get_wake_word(void) { return s_wake_word; }
esp_err_t settings_set_wake_word(const char *word)
{
    if (strcmp(word, "jarvis") != 0 && strcmp(word, "alexa") != 0 && strcmp(word, "hiesp") != 0)
        return ESP_ERR_INVALID_ARG;
    return save("wake_word", word, s_wake_word, sizeof(s_wake_word));
}

void settings_style_instruction(char *buf, size_t len)
{
    if (!s_style[0]) {
        buf[0] = 0;
        return;
    }
    snprintf(buf, len, "Always speak with this accent and style: %s. Use its pronunciation, intonation, "
             "vocabulary and spelling, and keep it the same in every reply. ", s_style);
}
esp_err_t settings_set_location(const char *l) { return save("location", l, s_location, sizeof(s_location)); }
bool settings_get_fahrenheit(void) { return s_fahrenheit; }
esp_err_t settings_set_fahrenheit(bool on)
{
    esp_err_t err = save_u8("fahrenheit", on);
    if (err == ESP_OK) s_fahrenheit = on;
    return err;
}
bool settings_get_search(void) { return s_search; }
esp_err_t settings_set_search(bool on)
{
    esp_err_t err = save_u8("search", on);
    if (err == ESP_OK) s_search = on;
    return err;
}

bool settings_get_battery_saver(void) { return s_saver; }
esp_err_t settings_set_battery_saver(bool on)
{
    esp_err_t err = save_u8("saver", on);
    if (err == ESP_OK) s_saver = on;
    return err;
}

const char *settings_get_ics(int slot) { return slot >= 0 && slot < 3 ? s_ics[slot] : ""; }
esp_err_t settings_set_ics(int slot, const char *url)
{
    if (slot < 0 || slot > 2 || strlen(url) >= SETTINGS_ICS_MAX) return ESP_ERR_INVALID_ARG;
    char key[5] = { 'i', 'c', 's', (char)('0' + slot), 0 };
    return save(key, url, s_ics[slot], sizeof(s_ics[slot]));
}

bool settings_get_transcripts(void) { return s_transcripts; }
esp_err_t settings_set_transcripts(bool on)
{
    esp_err_t err = save_u8("transcripts", on);
    if (err == ESP_OK) s_transcripts = on;
    return err;
}

bool settings_get_quiet(void) { return s_quiet; }
int settings_get_quiet_from(void) { return s_quiet_from; }
int settings_get_quiet_to(void) { return s_quiet_to; }

esp_err_t settings_set_quiet(bool on, int from_hour, int to_hour)
{
    if (from_hour < 0 || from_hour > 23 || to_hour < 0 || to_hour > 23) return ESP_ERR_INVALID_ARG;
    esp_err_t err = save_u8("quiet", on);
    if (err == ESP_OK) err = save_u8("quiet_from", (uint8_t)from_hour);
    if (err == ESP_OK) err = save_u8("quiet_to", (uint8_t)to_hour);
    if (err == ESP_OK) {
        s_quiet = on;
        s_quiet_from = from_hour;
        s_quiet_to = to_hour;
    }
    return err;
}

bool settings_quiet_now(void)
{
    if (!s_quiet || s_quiet_from == s_quiet_to) return false;
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    if (tm.tm_year <= 120) return false;              // clock not set yet: can't tell
    int h = tm.tm_hour;
    return s_quiet_from > s_quiet_to ? (h >= s_quiet_from || h < s_quiet_to)   // e.g. 22-7
                                     : (h >= s_quiet_from && h < s_quiet_to);
}

bool settings_get_open_wifi(void) { return s_open_wifi; }
esp_err_t settings_set_open_wifi(bool on)
{
    esp_err_t err = save_u8("open_wifi", on);
    if (err == ESP_OK) s_open_wifi = on;
    return err;
}

bool settings_get_barge_in(void) { return s_barge; }
esp_err_t settings_set_barge_in(bool on)
{
    esp_err_t err = save_u8("barge", on);
    if (err == ESP_OK) s_barge = on;
    return err;
}
bool settings_get_proactive(void) { return s_proactive; }
esp_err_t settings_set_proactive(bool on)
{
    esp_err_t err = save_u8("proactive", on);
    if (err == ESP_OK) s_proactive = on;
    return err;
}
