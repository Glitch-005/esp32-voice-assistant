// SPDX-License-Identifier: MIT
// Direct I2S audio for ESP32-S3 DevKitC-1 + INMP441 + MAX98357A.
// Mic: I2S0 RX, Philips 32-bit stereo slots; INMP441 L/R must be tied to GND.
// Speaker: I2S1 TX, Philips 16-bit stereo; mono samples are duplicated to L/R.
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/stream_buffer.h"
#include "freertos/idf_additions.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_timer.h"
#include "driver/i2s_std.h"
#include "board.h"
#include "dsp.h"
#include "audio.h"

static const char *TAG = "audio";

#define PLAY_BUF_BYTES       (512 * 1024)
#define CHUNK_BYTES          1024             // 512 mono int16 samples
#define PREBUFFER_MS         120
#define PREBUFFER_BYTES      (16000 * 2 * PREBUFFER_MS / 1000)
#define MIC_READ_FRAMES      256
#define VOICE_RING           64

static i2c_master_bus_handle_t s_i2c;
static i2s_chan_handle_t s_mic_rx;
static i2s_chan_handle_t s_spk_tx;
static int32_t *s_mic_dma;
static bool s_mic_ok;
static StreamBufferHandle_t s_play;
static volatile bool s_flush;
static volatile bool s_writing;
static volatile bool s_streaming;
static volatile int s_volume = 70;
static float s_level_db[1] = { -96.0f };
static esp_pm_lock_handle_t s_pm_lock;
static bool s_pm_locked;
static char s_health[128] = "nothing played yet";

static struct {
    int64_t t;
    uint8_t loud, pitch;
} s_voice[VOICE_RING];
static volatile unsigned s_voice_head;

i2c_master_bus_handle_t audio_i2c_bus(void) { return s_i2c; }

esp_err_t audio_i2c_init(void)
{
    if (s_i2c) return ESP_OK;
    i2c_master_bus_config_t cfg = {
        .i2c_port = BOARD_I2C_PORT,
        .sda_io_num = BOARD_I2C_SDA,
        .scl_io_num = BOARD_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    return i2c_new_master_bus(&cfg, &s_i2c);
}

static esp_err_t init_i2s(void)
{
    // Allocate each simplex channel on a different ESP32-S3 I2S peripheral.
    i2s_chan_config_t mic_chan = I2S_CHANNEL_DEFAULT_CONFIG(BOARD_MIC_I2S_PORT, I2S_ROLE_MASTER);
    mic_chan.dma_desc_num = 6;
    mic_chan.dma_frame_num = MIC_READ_FRAMES;
    esp_err_t err = i2s_new_channel(&mic_chan, NULL, &s_mic_rx);
    if (err != ESP_OK) return err;

    i2s_std_config_t mic_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(BOARD_I2S_SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT,
                                                         I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = BOARD_MIC_BCLK,
            .ws = BOARD_MIC_WS,
            .dout = I2S_GPIO_UNUSED,
            .din = BOARD_MIC_DIN,
            .invert_flags = { 0 },
        },
    };
    err = i2s_channel_init_std_mode(s_mic_rx, &mic_cfg);
    if (err != ESP_OK) return err;
    err = i2s_channel_enable(s_mic_rx);
    if (err != ESP_OK) return err;

    i2s_chan_config_t spk_chan = I2S_CHANNEL_DEFAULT_CONFIG(BOARD_SPK_I2S_PORT, I2S_ROLE_MASTER);
    // Give TX a deeper DMA queue than RX. Gemini/network scheduling can pause
    // the playback task briefly; 12 x 256 stereo frames provides 192 ms of
    // hardware-side buffering without changing the 16 kHz audio format.
    spk_chan.dma_desc_num = 12;
    spk_chan.dma_frame_num = MIC_READ_FRAMES;
    err = i2s_new_channel(&spk_chan, &s_spk_tx, NULL);
    if (err != ESP_OK) return err;

    i2s_std_config_t spk_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(BOARD_I2S_SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                         I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = BOARD_SPK_BCLK,
            .ws = BOARD_SPK_WS,
            .dout = BOARD_SPK_DOUT,
            .din = I2S_GPIO_UNUSED,
            .invert_flags = { 0 },
        },
    };
    err = i2s_channel_init_std_mode(s_spk_tx, &spk_cfg);
    if (err != ESP_OK) return err;
    return i2s_channel_enable(s_spk_tx);
}

static esp_err_t write_stereo(const int16_t *mono, size_t samples)
{
    // Small bounded stack buffer: 256 mono samples -> 512 stereo samples.
    int16_t stereo[MIC_READ_FRAMES * 2];
    while (samples) {
        size_t n = samples < MIC_READ_FRAMES ? samples : MIC_READ_FRAMES;
        int vol = s_volume;
        for (size_t i = 0; i < n; ++i) {
            int32_t v = ((int32_t)mono[i] * vol) / 100;
            if (v > 32767) v = 32767;
            if (v < -32768) v = -32768;
            stereo[2 * i] = (int16_t)v;
            stereo[2 * i + 1] = (int16_t)v;
        }
        size_t written = 0;
        esp_err_t err = i2s_channel_write(s_spk_tx, stereo, n * 2 * sizeof(int16_t),
                                          &written, 1000);
        if (err != ESP_OK) return err;
        if (written == 0) return ESP_FAIL;
        size_t sent = written / (2 * sizeof(int16_t));
        mono += sent;
        samples -= sent;
    }
    return ESP_OK;
}

static void prime_output(void)
{
    size_t last = 0;
    int still = 0;
    for (int i = 0; i < 15 && !s_flush; ++i) {
        size_t have = xStreamBufferBytesAvailable(s_play);
        if (have >= 16000 * 2 * 80 / 1000) break;  // 80 ms
        still = have == last ? still + 1 : 0;
        if (still >= 3) break;
        last = have;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    static const int16_t silence[256] = { 0 };
    for (int ms = 0; ms < 32; ms += 16) {
        if (write_stereo(silence, 256) != ESP_OK) break;
    }
}

static void note_voice(const int16_t *pcm, size_t samples, int64_t start_us)
{
    for (size_t off = 0; off < samples; off += 256) {
        size_t n = samples - off < 256 ? samples - off : 256;
        float loud, pitch;
        dsp_voice_features(pcm + off, n, &loud, &pitch);
        unsigned i = s_voice_head % VOICE_RING;
        s_voice[i].t = start_us + (int64_t)off * 1000000 / BOARD_I2S_SAMPLE_RATE;
        s_voice[i].loud = (uint8_t)(loud * 255);
        s_voice[i].pitch = (uint8_t)(pitch * 255);
        s_voice_head++;
    }
}

bool audio_voice_now(float *loudness, float *pitch)
{
    int64_t now = esp_timer_get_time();
    unsigned head = s_voice_head;
    for (unsigned k = 1; k <= VOICE_RING && k <= head; ++k) {
        unsigned i = (head - k) % VOICE_RING;
        if (s_voice[i].t <= now) {
            if (now - s_voice[i].t > 60000) break;
            *loudness = s_voice[i].loud / 255.0f;
            *pitch = s_voice[i].pitch / 255.0f;
            return true;
        }
    }
    *loudness = *pitch = 0;
    return false;
}

const char *audio_playback_health(void) { return s_health; }

static void play_task(void *arg)
{
    int16_t *chunk = heap_caps_malloc(CHUNK_BYTES, MALLOC_CAP_INTERNAL);
    assert(chunk);
    TickType_t last_audio = 0;
    for (;;) {
        if (s_flush) {
            xStreamBufferReset(s_play);
            s_flush = false;
        }
        // Always prebuffer the beginning of a playback burst, not only
        // Gemini streams. Short prompts and timer beeps can otherwise start
        // with just one 32 ms chunk and underrun while the producer/task wakes.
        if (!s_writing && xStreamBufferBytesAvailable(s_play) > 0) {
            TickType_t t0 = xTaskGetTickCount();
            size_t last = 0;
            int stable = 0;
            while (!s_flush &&
                   xStreamBufferBytesAvailable(s_play) < PREBUFFER_BYTES &&
                   xTaskGetTickCount() - t0 < pdMS_TO_TICKS(PREBUFFER_MS)) {
                size_t have = xStreamBufferBytesAvailable(s_play);
                stable = have == last ? stable + 1 : 0;
                if (stable >= 3) break;
                last = have;
                vTaskDelay(pdMS_TO_TICKS(20));
            }
            if (s_flush) continue;
        }

        size_t n = xStreamBufferReceive(s_play, chunk, CHUNK_BYTES, pdMS_TO_TICKS(100));
        if (n == 0) {
            if (s_writing) strlcpy(s_health, "playback completed", sizeof(s_health));
            s_writing = false;
            if (s_pm_lock && s_pm_locked &&
                xTaskGetTickCount() - last_audio > pdMS_TO_TICKS(1200)) {
                esp_pm_lock_release(s_pm_lock);
                s_pm_locked = false;
            }
            continue;
        }

        if (!s_writing) {
            s_writing = true;
            if (s_pm_lock && !s_pm_locked) {
                esp_pm_lock_acquire(s_pm_lock);
                s_pm_locked = true;
            }
            prime_output();
        }
        n &= ~(size_t)1;
        note_voice(chunk, n / sizeof(int16_t), esp_timer_get_time());
        if (write_stereo(chunk, n / sizeof(int16_t)) != ESP_OK) {
            ESP_LOGW(TAG, "I2S speaker write failed");
            strlcpy(s_health, "speaker I2S write failed", sizeof(s_health));
        }
        last_audio = xTaskGetTickCount();
    }
}

esp_err_t audio_init(void)
{
    esp_err_t err = audio_i2c_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2C init failed: %s", esp_err_to_name(err));
        return err;
    }
    err = init_i2s();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2S init failed: %s", esp_err_to_name(err));
        return err;
    }

    s_mic_dma = heap_caps_malloc(MIC_READ_FRAMES * 2 * sizeof(int32_t),
                                  MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    if (!s_mic_dma) return ESP_ERR_NO_MEM;
    s_mic_ok = true;

    uint8_t *storage = heap_caps_malloc(PLAY_BUF_BYTES + 1, MALLOC_CAP_SPIRAM);
    static StaticStreamBuffer_t sb;
    s_play = storage ? xStreamBufferCreateStatic(PLAY_BUF_BYTES, 1, storage, &sb) : NULL;
    if (!s_play) return ESP_ERR_NO_MEM;

    esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "audio_play", &s_pm_lock);
    if (xTaskCreatePinnedToCoreWithCaps(play_task, "audio_play", 4096, NULL, 7, NULL, 1,
                                        MALLOC_CAP_SPIRAM) != pdPASS) {
        if (xTaskCreatePinnedToCore(play_task, "audio_play", 4096, NULL, 7, NULL, 1) != pdPASS) { // fallback: internal RAM only if PSRAM stack allocation fails
            return ESP_FAIL;
        }
    }
    ESP_LOGI(TAG, "INMP441 mic ready on I2S0; MAX98357A speaker ready on I2S1 (%d Hz)",
             BOARD_I2S_SAMPLE_RATE);
    return ESP_OK;
}

bool audio_mic_ready(void) { return s_mic_ok; }

size_t audio_read_raw(int16_t *buf, size_t frames, int channels, uint32_t timeout_ticks)
{
    if (!s_mic_ok || !buf || channels != 1) return 0;
    uint32_t timeout_ms = timeout_ticks == portMAX_DELAY
                        ? 1000 : (uint32_t)pdTICKS_TO_MS(timeout_ticks);
    size_t done = 0;
    double sum = 0;
    while (done < frames) {
        size_t want = frames - done;
        if (want > MIC_READ_FRAMES) want = MIC_READ_FRAMES;
        size_t bytes_read = 0;
        esp_err_t err = i2s_channel_read(s_mic_rx, s_mic_dma,
                                         want * 2 * sizeof(int32_t),
                                         &bytes_read, timeout_ms);
        if (err != ESP_OK && err != ESP_ERR_TIMEOUT) return done;
        size_t got = bytes_read / (2 * sizeof(int32_t));
        if (!got) return done;
        for (size_t i = 0; i < got; ++i) {
            // INMP441 L/R is tied low: use the left slot (slot 0).
            // Its signed 24-bit sample is MSB-aligned in the 32-bit I2S slot.
            int16_t sample = (int16_t)(s_mic_dma[2 * i] >> 16);
            buf[done + i] = sample;
            sum += (double)sample * sample;
        }
        double rms = sqrt(sum / got) / 32768.0;
        s_level_db[0] = rms > 1e-5 ? (float)(20.0 * log10(rms)) : -96.0f;
        done += got;
        if (got < want) return done;
    }
    return done;
}

int audio_input_levels(float *db, int max)
{
    if (!s_mic_ok || !db || max < 1) return 0;
    db[0] = s_level_db[0];
    return 1;
}

esp_err_t audio_play_16k(const int16_t *pcm, size_t samples)
{
    if (!s_play || (!pcm && samples)) return ESP_ERR_INVALID_STATE;
    const uint8_t *p = (const uint8_t *)pcm;
    size_t left = samples * sizeof(int16_t);
    while (left) {
        size_t sent = xStreamBufferSend(s_play, p, left, pdMS_TO_TICKS(500));
        if (sent == 0 && s_flush) return ESP_OK;
        if (sent == 0) return ESP_ERR_TIMEOUT;
        p += sent;
        left -= sent;
    }
    return ESP_OK;
}

static dsp_resampler_t s_rs;
static int16_t s_rs_out[DSP_RESAMPLE_MAX_OUT(6000)];

esp_err_t audio_play(const int16_t *pcm, size_t samples)
{
    if (!s_play) return ESP_ERR_INVALID_STATE;
    s_streaming = true;
    while (samples) {
        size_t n = samples < 6000 ? samples : 6000;
        size_t out = dsp_resample_24_16(&s_rs, pcm, n, s_rs_out);
        if (out) {
            esp_err_t err = audio_play_16k(s_rs_out, out);
            if (err != ESP_OK) return err;
        }
        pcm += n;
        samples -= n;
    }
    return ESP_OK;
}

void audio_stream_begin(void) { s_streaming = true; }
void audio_stream_end(void) { s_streaming = false; }

void audio_flush_playback(void)
{
    s_streaming = false;
    s_flush = true;
    dsp_resampler_reset(&s_rs);
}

bool audio_is_playing(void)
{
    return s_play && (s_writing || xStreamBufferBytesAvailable(s_play) > 0);
}

void audio_set_volume(int volume)
{
    s_volume = volume < 0 ? 0 : volume > 100 ? 100 : volume;
}

void audio_wait_idle(int timeout_ms)
{
    vTaskDelay(pdMS_TO_TICKS(300));
    for (int t = 0; t < timeout_ms && audio_is_playing(); t += 50) {
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    vTaskDelay(pdMS_TO_TICKS(250));
}

esp_err_t audio_expander_set(int pin, bool high)
{
    (void)pin;
    (void)high;
    return ESP_ERR_INVALID_STATE;  // no IO expander on this board
}
