// SPDX-License-Identifier: MIT
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_afe_sr_models.h"
#include "esp_wn_models.h"
#include "model_path.h"
#include "audio.h"
#include "wakeword.h"
#include "settings.h"

static const char *TAG = "wakeword";

static const esp_afe_sr_iface_t *s_afe;
static esp_afe_sr_data_t *s_data;
static wakeword_config_t s_cfg;
static volatile bool s_conversing;
static volatile bool s_allow_while_playing;   // alarm ringing: "Jarvis" stops it

// Capture (microphone test)
static struct {
    volatile bool active;
    int16_t *buf;
    size_t max, len;
    bool heard;
    TickType_t last_speech;
    SemaphoreHandle_t done;
} s_cap;
#define CAPTURE_END_SILENCE_MS 700

static void capture_frame(const int16_t *pcm, size_t n, bool speech)
{
    TickType_t now = xTaskGetTickCount();
    if (speech) {
        s_cap.heard = true;
        s_cap.last_speech = now;
    }
    if (s_cap.heard && s_cap.len < s_cap.max) {
        size_t take = n < s_cap.max - s_cap.len ? n : s_cap.max - s_cap.len;
        memcpy(s_cap.buf + s_cap.len, pcm, take * sizeof(int16_t));
        s_cap.len += take;
    }
    bool ended = s_cap.heard && now - s_cap.last_speech > pdMS_TO_TICKS(CAPTURE_END_SILENCE_MS);
    if (ended || s_cap.len >= s_cap.max) {
        s_cap.active = false;
        xSemaphoreGive(s_cap.done);
    }
}

static void feed_task(void *arg)
{
    const int chunk = s_afe->get_feed_chunksize(s_data);     // samples per channel
    const int channels = s_afe->get_feed_channel_num(s_data);
    int16_t *buf = heap_caps_malloc(chunk * channels * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    assert(buf);

    for (;;) {
        // I2S may return fewer frames than requested. Preserve those samples
        // and accumulate a complete AFE frame instead of silently discarding
        // partial reads (which can leave the AFE feed ringbuffer empty).
        size_t filled = 0;
        while (filled < (size_t)chunk) {
            size_t got = audio_read_raw(buf + filled, (size_t)chunk - filled,
                                        channels, pdMS_TO_TICKS(100));
            if (got > 0) {
                filled += got;
            } else {
                vTaskDelay(pdMS_TO_TICKS(2));  // no mic data: yield without losing a partial frame
            }
        }
        s_afe->feed(s_data, buf);
    }
}

static void fetch_task(void *arg)
{
    for (;;) {
        afe_fetch_result_t *res = s_afe->fetch_with_delay(s_data, pdMS_TO_TICKS(100));
        if (!res || res->ret_value == ESP_FAIL || res->data_size <= 0) {
            vTaskDelay(pdMS_TO_TICKS(10));     // never spin: other tasks (web server) need the CPU
            continue;
        }
        if (s_cap.active) {
            capture_frame(res->data, res->data_size / sizeof(int16_t), res->vad_state == VAD_SPEECH);
            continue;
        }
        // Ignore detections while (or just after) the speaker plays: the device
        // says "Jarvis" itself in some messages.
        static TickType_t last_playing;
        if (audio_is_playing()) last_playing = xTaskGetTickCount();
        bool own_voice = xTaskGetTickCount() - last_playing < pdMS_TO_TICKS(600);
        if (!s_conversing && res->wakeup_state == WAKENET_DETECTED && own_voice && !s_allow_while_playing) {
            ESP_LOGI(TAG, "ignored wake word from our own speaker");
            continue;
        }
        if (!s_conversing && res->wakeup_state == WAKENET_DETECTED) {
            ESP_LOGI(TAG, "wake word detected");
            if (s_cfg.on_wake) {
                s_cfg.on_wake(s_cfg.ctx);
            }
            continue;
        }
        if (s_conversing && s_cfg.on_audio) {
            s_cfg.on_audio(res->data, res->data_size / sizeof(int16_t),
                           res->vad_state == VAD_SPEECH, s_cfg.ctx);
        }
    }
}

esp_err_t wakeword_start(const wakeword_config_t *cfg)
{
    s_cfg = *cfg;

    srmodel_list_t *models = esp_srmodel_init("model");
    if (!models) {
        ESP_LOGE(TAG, "no speech models found in the 'model' partition");
        return ESP_ERR_NOT_FOUND;
    }

    afe_config_t *afe_cfg = afe_config_init(CONFIG_VA_AFE_INPUT_FORMAT, models,
                                            AFE_TYPE_SR, AFE_MODE_HIGH_PERF);
    if (!afe_cfg) {
        return ESP_FAIL;
    }
    const char *wake_word = settings_get_wake_word();
    const char *model_keyword = strcmp(wake_word, "alexa") == 0 ? "alexa" :
                                strcmp(wake_word, "hiesp") == 0 ? "hiesp" : "jarvis";
    afe_cfg->wakenet_model_name = esp_srmodel_filter(models, ESP_WN_PREFIX, model_keyword);
    if (!afe_cfg->wakenet_model_name) {
        ESP_LOGE(TAG, "wake word model for '%s' not found; enable it in menuconfig "
                      "(ESP Speech Recognition > Load Multiple Wake Words)", wake_word);
        afe_config_free(afe_cfg);
        return ESP_ERR_NOT_FOUND;
    }
    // Only the selected word should be active. ESP-SR may populate a second
    // WakeNet model from menuconfig; leaving it enabled lets other words trigger.
    afe_cfg->wakenet_model_name_2 = NULL;
    afe_cfg->memory_alloc_mode = AFE_MEMORY_ALLOC_MORE_PSRAM;
    afe_cfg = afe_config_check(afe_cfg);
    if (!afe_cfg) {
        ESP_LOGE(TAG, "AFE configuration validation failed");
        return ESP_FAIL;
    }
    // Keep the single-word selection after validation too.
    afe_cfg->wakenet_model_name_2 = NULL;

    s_afe = esp_afe_handle_from_config(afe_cfg);
    if (!s_afe) {
        ESP_LOGE(TAG, "could not create AFE interface");
        afe_config_free(afe_cfg);
        return ESP_FAIL;
    }
    s_data = s_afe->create_from_config(afe_cfg);
    afe_config_free(afe_cfg);
    if (!s_data) {
        ESP_LOGE(TAG, "could not create AFE data");
        return ESP_FAIL;
    }
    s_afe->print_pipeline(s_data);
    ESP_LOGI(TAG, "listening for wake word: %s", wake_word);

    // Below the web server / networking priorities so setup stays responsive.
    xTaskCreatePinnedToCore(feed_task, "afe_feed", 8 * 1024, NULL, 4, NULL, 0);
    xTaskCreatePinnedToCore(fetch_task, "afe_fetch", 8 * 1024, NULL, 6, NULL, 1);
    return ESP_OK;
}

void wakeword_listen(void)
{
    s_conversing = false;
    s_afe->enable_wakenet(s_data);
}

void wakeword_converse(void)
{
    s_afe->disable_wakenet(s_data);
    s_conversing = true;
}

bool wakeword_is_idle(void)
{
    return s_afe && !s_conversing && !s_cap.active;
}

int wakeword_capture(int16_t *buf, size_t max_samples, int timeout_ms)
{
    if (!wakeword_is_idle()) return -1;
    if (!s_cap.done) s_cap.done = xSemaphoreCreateBinary();
    xSemaphoreTake(s_cap.done, 0);                     // clear a stale signal

    s_afe->disable_wakenet(s_data);
    s_cap.buf = buf;
    s_cap.max = max_samples;
    s_cap.len = 0;
    s_cap.heard = false;
    s_cap.last_speech = xTaskGetTickCount();
    s_cap.active = true;

    if (xSemaphoreTake(s_cap.done, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
        s_cap.active = false;                          // timed out
        vTaskDelay(pdMS_TO_TICKS(50));                 // let the fetch task notice
    }
    s_afe->enable_wakenet(s_data);
    return s_cap.heard ? (int)s_cap.len : 0;
}

void wakeword_allow_while_playing(bool allow) { s_allow_while_playing = allow; }
