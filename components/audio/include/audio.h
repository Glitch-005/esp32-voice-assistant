// SPDX-License-Identifier: MIT
//
// Audio for ESP32-S3 DevKitC-1:
// INMP441 microphone on I2S0 RX; MAX98357A amplifier on I2S1 TX.
// One microphone channel is supplied to ESP-SR; no hardware AEC reference exists.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "driver/i2c_master.h"

/** Initialize the shared I2C bus independently of audio hardware. */
esp_err_t audio_i2c_init(void);
/** Initialize I2C, both I2S ports, and playback. */
esp_err_t audio_init(void);
/** Shared I2C bus for optional peripherals. NULL if initialization failed. */
i2c_master_bus_handle_t audio_i2c_bus(void);

/** Recent microphone level in dBFS. Returns 1 when the mic is ready. */
int audio_input_levels(float *db, int max);
/** True once the microphone is running. */
bool audio_mic_ready(void);
/** Read mono 16-bit microphone frames for the AFE. channels must be 1. */
size_t audio_read_raw(int16_t *buf, size_t frames, int channels, uint32_t timeout_ticks);

/** Queue 16 kHz mono PCM for playback. */
esp_err_t audio_play_16k(const int16_t *pcm, size_t samples);
/** Queue 24 kHz mono PCM from Gemini (resampled to 16 kHz). */
esp_err_t audio_play(const int16_t *pcm, size_t samples);
void audio_stream_begin(void);
void audio_stream_end(void);
void audio_flush_playback(void);
bool audio_is_playing(void);
void audio_wait_idle(int timeout_ms);
void audio_set_volume(int volume);
bool audio_voice_now(float *loudness, float *pitch);
const char *audio_playback_health(void);

/** This board has no IO expander; retained for compatibility with optional callers. */
esp_err_t audio_expander_set(int pin, bool high);
