// SPDX-License-Identifier: MIT
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_attr.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_audio_simple_dec.h"
#include "esp_mp3_dec.h"
#include "esp_aac_dec.h"
#include "audio.h"
#include "dsp.h"
#include "media.h"

static const char *TAG = "media";
#define UA "esp32-voice-assistant/1.0 (open-source voice assistant)"
static const char *const HOSTS[] = { "de1.api.radio-browser.info", "fi1.api.radio-browser.info",
                                     "at1.api.radio-browser.info", "nl1.api.radio-browser.info" };
#define IN_CHUNK  4096
#define RETRIES   3

static TaskHandle_t s_task;
static volatile bool s_stop, s_playing;
static bool s_next_repeat = true, s_repeat_stream = true;
EXT_RAM_BSS_ATTR static char s_next_url[400], s_next_name[96];
// In PSRAM: internal RAM is scarce.
EXT_RAM_BSS_ATTR static char s_url[400], s_name[96];
EXT_RAM_BSS_ATTR static char s_status[160];

// ---------------------------------------------------------------- directory

/** GET a small JSON answer from Radio Browser (tries its servers in turn). Caller frees. */
static char *api_get(const char *path)
{
    for (size_t h = 0; h < sizeof(HOSTS) / sizeof(HOSTS[0]); h++) {
        char url[400];
        snprintf(url, sizeof(url), "https://%s%s", HOSTS[h], path);
        esp_http_client_config_t cfg = {
            .url = url, .crt_bundle_attach = esp_crt_bundle_attach, .timeout_ms = 8000,
            .user_agent = UA, .buffer_size = 2048,
        };
        esp_http_client_handle_t c = esp_http_client_init(&cfg);
        if (!c) return NULL;
        char *buf = NULL;
        if (esp_http_client_open(c, 0) == ESP_OK && esp_http_client_fetch_headers(c) >= 0 &&
            esp_http_client_get_status_code(c) == 200) {
            size_t cap = 64 * 1024, got = 0;
            buf = heap_caps_malloc(cap + 1, MALLOC_CAP_SPIRAM);
            int r;
            while (buf && got < cap && (r = esp_http_client_read(c, buf + got, cap - got)) > 0) got += r;
            if (buf) buf[got] = 0;
        }
        esp_http_client_close(c);
        esp_http_client_cleanup(c);
        if (buf) return buf;
        ESP_LOGW(TAG, "%s didn't answer; trying another server", HOSTS[h]);
    }
    return NULL;
}

static void url_encode(const char *in, char *out, size_t len)
{
    size_t o = 0;
    for (; *in && o + 4 < len; in++) {
        unsigned char c = (unsigned char)*in;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_') {
            out[o++] = (char)c;
        } else {
            o += snprintf(out + o, len - o, "%%%02X", c);
        }
    }
    out[o] = 0;
}

int media_find_stations(const char *query, media_station_t *out, int max)
{
    char q[160], path[256];
    url_encode(query ? query : "", q, sizeof(q));
    snprintf(path, sizeof(path), "/json/stations/search?name=%s&limit=15&hidebroken=true&order=clickcount&reverse=true", q);
    char *json = api_get(path);
    if (!json) return -1;
    int n = media_parse_stations(json, out, max);
    free(json);
    return n;
}

int media_find_genre(const char *genre, media_station_t *out, int max)
{
    char q[96], path[224];
    url_encode(genre ? genre : "", q, sizeof(q));
    snprintf(path, sizeof(path), "/json/stations/search?tag=%s&limit=15&hidebroken=true&order=clickcount&reverse=true", q);
    char *json = api_get(path);
    if (!json) return -1;
    int n = media_parse_stations(json, out, max);
    free(json);
    return n;
}



/** Fetch a small public Internet Archive API response. Caller frees the returned buffer. */
static char *archive_get(const char *path)
{
    char url[1900];
    if (snprintf(url, sizeof(url), "https://archive.org%s", path) >= (int)sizeof(url)) return NULL;
    esp_http_client_config_t cfg = {
        .url = url, .crt_bundle_attach = esp_crt_bundle_attach, .timeout_ms = 12000,
        .user_agent = UA, .buffer_size = 2048,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return NULL;
    char *buf = NULL;
    if (esp_http_client_open(c, 0) == ESP_OK && esp_http_client_fetch_headers(c) >= 0 &&
        esp_http_client_get_status_code(c) == 200) {
        size_t cap = 64 * 1024, got = 0;
        buf = heap_caps_malloc(cap + 1, MALLOC_CAP_SPIRAM);
        int r;
        while (buf && got < cap && (r = esp_http_client_read(c, buf + got, cap - got)) > 0) got += r;
        if (buf) buf[got] = 0;
    }
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    return buf;
}

static bool archive_license_ok(const char *license)
{
    return license &&
        (strstr(license, "creativecommons.org/publicdomain/zero/1.0") ||
         strstr(license, "creativecommons.org/publicdomain/mark/1.0"));
}

/** Search only public-domain / CC0 audio items; results are short-lived tool choices. */
int media_find_tracks(const char *query, media_track_t *out, int max)
{
    if (!query || !query[0] || !out || max <= 0) return 0;
    char clean[96];
    size_t n = 0;
    for (const unsigned char *p = (const unsigned char *)query; *p && n + 1 < sizeof(clean); p++) {
        unsigned char c = *p;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c >= 0x80 || c == ' ' || c == '-' || c == '\'') {
            clean[n++] = (char)c;
        }
    }
    while (n && clean[n - 1] == ' ') n--;
    clean[n] = 0;
    if (!n) return 0;

    char lucene[480], encoded[1440], path[1700];
    snprintf(lucene, sizeof(lucene),
        "mediatype:audio AND (title:\"%s\" OR creator:\"%s\") AND "
        "(licenseurl:http*creativecommons.org/publicdomain/zero/1.0* OR "
        "licenseurl:http*creativecommons.org/publicdomain/mark/1.0*)", clean, clean);
    url_encode(lucene, encoded, sizeof(encoded));
    snprintf(path, sizeof(path),
        "/advancedsearch.php?q=%s&fl[]=identifier&fl[]=title&fl[]=creator&fl[]=licenseurl&rows=12&output=json",
        encoded);
    char *json = archive_get(path);
    if (!json) return -1;
    cJSON *root = cJSON_Parse(json);
    free(json);
    if (!root) return -1;
    const cJSON *response = cJSON_GetObjectItem(root, "response");
    const cJSON *docs = cJSON_GetObjectItem(response, "docs");
    int count = 0;
    const cJSON *doc;
    cJSON_ArrayForEach(doc, docs) {
        if (count >= max) break;
        const char *id = cJSON_GetStringValue(cJSON_GetObjectItem(doc, "identifier"));
        const char *title = cJSON_GetStringValue(cJSON_GetObjectItem(doc, "title"));
        const char *creator = cJSON_GetStringValue(cJSON_GetObjectItem(doc, "creator"));
        const char *license = cJSON_GetStringValue(cJSON_GetObjectItem(doc, "licenseurl"));
        if (!id || !title || !archive_license_ok(license)) continue;
        strlcpy(out[count].identifier, id, sizeof(out[count].identifier));
        strlcpy(out[count].title, title, sizeof(out[count].title));
        strlcpy(out[count].creator, creator ? creator : "Unknown artist", sizeof(out[count].creator));
        count++;
    }
    cJSON_Delete(root);
    return count;
}

/** Resolve a selected archive item to a direct MP3 file after checking its license metadata. */
esp_err_t media_select_track(const char *identifier, const char *title)
{
    if (!identifier || !identifier[0] || strlen(identifier) >= 96) return ESP_ERR_INVALID_ARG;
    for (const char *p = identifier; *p; p++) {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
              (*p >= '0' && *p <= '9') || *p == '-' || *p == '_' || *p == '.')) return ESP_ERR_INVALID_ARG;
    }
    char idenc[128], path[224];
    url_encode(identifier, idenc, sizeof(idenc));
    snprintf(path, sizeof(path), "/metadata/%s/metadata", idenc);
    char *json = archive_get(path);
    if (!json) return ESP_ERR_NOT_FOUND;
    cJSON *meta_root = cJSON_Parse(json);
    free(json);
    if (!meta_root) return ESP_ERR_INVALID_RESPONSE;
    const cJSON *metadata = cJSON_GetObjectItem(meta_root, "result");
    if (!cJSON_IsObject(metadata)) metadata = meta_root;
    const char *license = cJSON_GetStringValue(cJSON_GetObjectItem(metadata, "licenseurl"));
    bool license_ok = archive_license_ok(license);
    cJSON_Delete(meta_root);
    if (!license_ok) return ESP_ERR_NOT_SUPPORTED;

    snprintf(path, sizeof(path), "/metadata/%s/files?count=100", idenc);
    json = archive_get(path);
    if (!json) return ESP_ERR_NOT_FOUND;
    cJSON *files_root = cJSON_Parse(json);
    free(json);
    if (!files_root) return ESP_ERR_INVALID_RESPONSE;
    const cJSON *files = cJSON_IsArray(files_root) ? files_root : cJSON_GetObjectItem(files_root, "result");
    if (!cJSON_IsArray(files)) {
        cJSON_Delete(files_root);
        return ESP_ERR_NOT_SUPPORTED;
    }

    const char *filename = NULL;
    const cJSON *file;
    cJSON_ArrayForEach(file, files) {
        const char *name = cJSON_GetStringValue(cJSON_GetObjectItem(file, "name"));
        if (!name || strlen(name) >= 120 || strchr(name, '/') || strstr(name, "..")) continue;
        size_t len = strlen(name);
        if (len > 4 && !strcasecmp(name + len - 4, ".mp3")) {
            filename = name;
            break;
        }
    }
    if (!filename) {
        cJSON_Delete(files_root);
        return ESP_ERR_NOT_SUPPORTED;
    }
    char file_copy[120], fileenc[360], url[400];
    strlcpy(file_copy, filename, sizeof(file_copy));
    cJSON_Delete(files_root);
    url_encode(file_copy, fileenc, sizeof(fileenc));
    if (snprintf(url, sizeof(url), "https://archive.org/download/%s/%s", idenc, fileenc) >= (int)sizeof(url))
        return ESP_ERR_INVALID_SIZE;
    strlcpy(s_next_url, url, sizeof(s_next_url));
    strlcpy(s_next_name, title && title[0] ? title : "music track", sizeof(s_next_name));
    s_next_repeat = false;
    return ESP_OK;
}

// ---------------------------------------------------------------- playing

static void set_status(const char *fmt, const char *a)
{
    snprintf(s_status, sizeof(s_status), fmt, a);
    ESP_LOGI(TAG, "%s", s_status);
}

/** Play one connection of the stream until it ends, fails or is stopped. Returns false on a
 *  failure that won't be fixed by reconnecting. */
static bool play_once(bool *played_something)
{
    esp_http_client_config_t cfg = {
        .url = s_url, .crt_bundle_attach = esp_crt_bundle_attach, .timeout_ms = 15000,
        .user_agent = UA, .buffer_size = 4096, .max_redirection_count = 5,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return false;
    esp_http_client_set_header(c, "Icy-MetaData", "0");      // no song titles mixed into the audio
    bool keep_trying = true;
    uint8_t *in = heap_caps_malloc(IN_CHUNK, MALLOC_CAP_SPIRAM);
    uint32_t out_cap = 8192;
    uint8_t *pcm = heap_caps_malloc(out_cap, MALLOC_CAP_SPIRAM);
    int16_t *mono = heap_caps_malloc(4608 * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    int16_t *s16 = heap_caps_malloc((4608 * 16000 / 8000 + 8) * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    esp_audio_simple_dec_handle_t dec = NULL;
    if (!in || !pcm || !mono || !s16) goto done;
    if (esp_http_client_open(c, 0) != ESP_OK) {
        set_status("couldn't connect to %s", s_name);
        goto done;
    }

    // The streaming-reader API does not run the blocking perform() redirect
    // loop. Follow station redirects explicitly before handing data to the decoder.
    int status = 0;
    int redirects = 0;
    for (;;) {
        if (esp_http_client_fetch_headers(c) < 0) {
            set_status("couldn't connect to %s", s_name);
            goto done;
        }
        status = esp_http_client_get_status_code(c);
        if (status != 301 && status != 302 && status != 303 &&
            status != 307 && status != 308) {
            break;
        }
        if (redirects >= 5 || esp_http_client_set_redirection(c) != ESP_OK) {
            char why[48];
            snprintf(why, sizeof(why), "HTTP %d redirect", status);
            set_status("the station's stream answered %s", why);
            keep_trying = false;
            goto done;
        }
        ESP_LOGI(TAG, "following stream redirect (%d/5)", redirects + 1);
        esp_http_client_close(c);
        if (esp_http_client_open(c, 0) != ESP_OK) {
            set_status("couldn't connect to %s", s_name);
            goto done;
        }
        redirects++;
    }

    if (status != 200) {
        char why[48];
        snprintf(why, sizeof(why), "HTTP %d", status);
        set_status("the station's stream answered %s", why);
        keep_trying = status >= 500;
        goto done;
    }
    char *ct = NULL;
    esp_http_client_get_header(c, "Content-Type", &ct);
    media_codec_t codec = media_codec_from(ct, s_url);
    if (codec == MEDIA_CODEC_HLS || codec == MEDIA_CODEC_OTHER) {
        set_status("%s streams in a format the board can't play (only MP3 and AAC)", s_name);
        keep_trying = false;
        goto done;
    }
    esp_audio_simple_dec_cfg_t dcfg = {
        .dec_type = codec == MEDIA_CODEC_AAC ? ESP_AUDIO_SIMPLE_DEC_TYPE_AAC : ESP_AUDIO_SIMPLE_DEC_TYPE_MP3,
    };
    if (esp_audio_simple_dec_open(&dcfg, &dec) != ESP_AUDIO_ERR_OK) {
        set_status("couldn't start the decoder for %s", s_name);
        keep_trying = false;
        goto done;
    }
    set_status("playing %s", s_name);
    dsp_any_resampler_t rs;
    int rate = 0, channels = 0;
    while (!s_stop) {
        int r = esp_http_client_read(c, (char *)in, IN_CHUNK);
        if (r <= 0) break;                                    // stream ended or dropped
        esp_audio_simple_dec_raw_t raw = { .buffer = in, .len = (uint32_t)r };
        while (raw.len && !s_stop) {
            esp_audio_simple_dec_out_t out = { .buffer = pcm, .len = out_cap };
            esp_audio_err_t e = esp_audio_simple_dec_process(dec, &raw, &out);
            if (e == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH) {
                uint8_t *bigger = heap_caps_realloc(pcm, out.needed_size, MALLOC_CAP_SPIRAM);
                if (!bigger) goto done;
                pcm = bigger;
                out_cap = out.needed_size;
                continue;
            }
            if (e != ESP_AUDIO_ERR_OK) {                       // a damaged frame: skip this chunk
                break;
            }
            raw.buffer += raw.consumed;
            raw.len -= raw.consumed;
            if (!out.decoded_size) continue;
            if (!rate) {
                esp_audio_simple_dec_info_t info = {0};
                esp_audio_simple_dec_get_info(dec, &info);
                if (info.bits_per_sample != 16 || !info.sample_rate || !info.channel) continue;
                rate = (int)info.sample_rate;
                channels = info.channel;
                dsp_any_reset(&rs, rate);
                ESP_LOGI(TAG, "%s: %d Hz, %d channel(s)", s_name, rate, channels);
            }
            // To mono 16 kHz, in pieces that fit the buffers.
            const int16_t *p = (const int16_t *)pcm;
            size_t frames = out.decoded_size / (2 * channels);
            for (size_t off = 0; off < frames && !s_stop; off += 4608) {
                size_t k = frames - off < 4608 ? frames - off : 4608;
                for (size_t i = 0; i < k; i++) {
                    int sum = 0;
                    for (int ch = 0; ch < channels; ch++) sum += p[(off + i) * channels + ch];
                    mono[i] = (int16_t)(sum / channels);
                }
                size_t m = dsp_any_to_16k(&rs, mono, k, s16);
                if (m) {
                    esp_err_t play_err = audio_play_16k(s16, m); // blocks while the speaker catches up
                    if (play_err != ESP_OK) {
                        ESP_LOGW(TAG, "media audio queue stalled: %s", esp_err_to_name(play_err));
                        set_status("audio playback stalled for %s", s_name);
                        goto done;
                    }
                }
                *played_something = true;
            }
        }
    }
done:
    if (dec) esp_audio_simple_dec_close(dec);
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    free(in);
    free(pcm);
    free(mono);
    free(s16);
    return keep_trying;
}

static void player_task(void *arg)
{
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        s_playing = true;
        bool ever = false;
        for (int attempt = 0; attempt <= RETRIES && !s_stop; attempt++) {
            bool played = false;
            bool retry = play_once(&played);
            ever |= played;
            if (s_stop || !s_repeat_stream || !retry) break;  // songs are finite; radio reconnects
            if (played) attempt = 0;                          // it was working: a drop, reconnect
            ESP_LOGW(TAG, "%s: stream ended, reconnecting", s_name);
            vTaskDelay(pdMS_TO_TICKS(1500));
        }
        if (s_stop) set_status("stopped%s", "");
        else if (ever && !s_repeat_stream) {
            audio_wait_idle(15000);                           // drain the final song audio
            set_status("finished %s", s_name);
        } else if (ever) set_status("%s stopped streaming", s_name);
        s_playing = false;
    }
}

esp_err_t media_init(void)
{
    esp_mp3_dec_register();                                   // only MP3 and AAC: keeps the firmware small
    esp_aac_dec_register();
    // Stack in PSRAM: it streams, decodes and plays; it never writes flash.
    return xTaskCreateWithCaps(player_task, "media", 8192, NULL, 5, &s_task, MALLOC_CAP_SPIRAM) == pdPASS
               ? ESP_OK : ESP_ERR_NO_MEM;
}

esp_err_t media_select(const char *uuid, const char *name)
{
    if (!uuid || !uuid[0]) return ESP_ERR_INVALID_ARG;
    char path[96], q[48];
    url_encode(uuid, q, sizeof(q));
    snprintf(path, sizeof(path), "/json/stations/byuuid/%s", q);
    char *json = api_get(path);
    if (!json) return ESP_ERR_NOT_FOUND;
    bool ok = media_station_url(json, s_next_url, sizeof(s_next_url));
    free(json);
    if (!ok) return ESP_ERR_NOT_FOUND;
    strlcpy(s_next_name, name && name[0] ? name : "the station", sizeof(s_next_name));
    s_next_repeat = true;
    return ESP_OK;
}

bool media_start_selected(void)
{
    if (!s_task || !s_next_url[0]) return false;
    media_stop();
    for (int i = 0; i < 100 && s_playing; i++) vTaskDelay(pdMS_TO_TICKS(50));
    strlcpy(s_url, s_next_url, sizeof(s_url));
    strlcpy(s_name, s_next_name, sizeof(s_name));
    s_repeat_stream = s_next_repeat;
    s_next_url[0] = 0;
    s_stop = false;
    s_playing = true;                                         // so callers see it at once
    set_status("connecting to %s", s_name);
    xTaskNotifyGive(s_task);
    return true;
}

void media_stop(void)
{
    if (!s_playing) return;
    s_stop = true;
    audio_flush_playback();
}

bool media_playing(void) { return s_playing; }
const char *media_status(void) { return s_status[0] ? s_status : "stopped"; }
