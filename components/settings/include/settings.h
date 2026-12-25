// SPDX-License-Identifier: MIT
// User settings stored in NVS (namespace "va"), written by the setup page.
// Never compiled into the firmware image, except menuconfig fallbacks for dev builds.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#define SETTINGS_API_KEY_MAX 128
#define SETTINGS_TZ_MAX      64
#define SETTINGS_NAME_MAX    32
#define SETTINGS_MODEL_MAX   64
#define SETTINGS_VOICE_MAX   24

esp_err_t settings_init(void);

const char *settings_get_tz(void);         // POSIX TZ string
/** OLED clock format preference. True = 24-hour, false = 12-hour. Default: 24-hour. */
bool settings_get_24_hour_clock(void);
esp_err_t settings_set_24_hour_clock(bool use_24_hour);
const char *settings_get_name(void);       // assistant's name
bool settings_has_api_key(void);
/** Copies the API key into buf. Never expose it over the network. */
esp_err_t settings_get_api_key(char *buf, size_t len);
/** Last 4 characters of the key for display, e.g. "x7Qa". Empty if unset. */
void settings_api_key_hint(char *buf, size_t len);

esp_err_t settings_set_tz(const char *tz);
esp_err_t settings_set_name(const char *name);
esp_err_t settings_set_api_key(const char *key);

/** Gemini Live model id (no "models/" prefix) and prebuilt voice name. */
const char *settings_get_model(void);
const char *settings_get_voice(void);
esp_err_t settings_set_model(const char *model);
esp_err_t settings_set_voice(const char *voice);

/** Accent and speaking style for every line Jarvis speaks, e.g. "a refined British
 *  accent, like a butler". Empty = Gemini's natural default. */
#define SETTINGS_STYLE_MAX 128
const char *settings_get_style(void);
esp_err_t settings_set_style(const char *style);
/** Accent region sent to Gemini as the voice's language code ("en-GB", "en-AU", "en-IN",
 *  "en-US"), or "" for the model's default. */
const char *settings_get_language(void);
esp_err_t settings_set_language(const char *code);

/** Fixed language for Gemini conversations: en, ar-fusha, or ar-egyptian. */
const char *settings_get_conversation_language(void);
esp_err_t settings_set_conversation_language(const char *language);

/** Selected WakeNet model: jarvis (default), alexa, or hiesp (Hi, ESP). */
const char *settings_get_wake_word(void);
esp_err_t settings_set_wake_word(const char *word);
/** The style as a sentence for a system instruction ("" if none). */
void settings_style_instruction(char *buf, size_t len);

/** Home location for weather ("Boston, MA"), temperature units, web search. */
#define SETTINGS_LOCATION_MAX 64
const char *settings_get_location(void);
esp_err_t settings_set_location(const char *location);
bool settings_get_fahrenheit(void);
esp_err_t settings_set_fahrenheit(bool on);
bool settings_get_search(void);
esp_err_t settings_set_search(bool on);

/** Let the user interrupt the assistant while it talks. Default on. */
bool settings_get_barge_in(void);
esp_err_t settings_set_barge_in(bool on);
/** Only answer speech meant for the assistant (Gemini "proactive audio"). Default on. */
bool settings_get_proactive(void);
esp_err_t settings_set_proactive(bool on);

/** Battery saver: Wi-Fi off after a few quiet minutes when running on battery. Default on. */
bool settings_get_battery_saver(void);
esp_err_t settings_set_battery_saver(bool on);

/** Join open Wi-Fi (no password) when none of the saved networks is around. Default on. */
bool settings_get_open_wifi(void);
esp_err_t settings_set_open_wifi(bool on);

/** Quiet at night: no status announcements between from_hour and to_hour (local time).
 *  Alarms, timers, the intercom and answers to "Jarvis" still speak. Default on, 22-7. */
bool settings_get_quiet(void);
int settings_get_quiet_from(void);
int settings_get_quiet_to(void);
esp_err_t settings_set_quiet(bool on, int from_hour, int to_hour);
/** True now, if quiet hours are on and the clock is set. */
bool settings_quiet_now(void);

/** Subscribed calendar links (iCalendar, https:// or webcal://), slots 0..2; "" = none.
 *  Secret (a Google secret address works like a password): never shown back in full. */
#define SETTINGS_ICS_MAX 300
const char *settings_get_ics(int slot);
esp_err_t settings_set_ics(int slot, const char *url);

/** Keep text transcripts of conversations on the microSD card. Default on. */
bool settings_get_transcripts(void);
esp_err_t settings_set_transcripts(bool on);

/** Spoken status messages ("I need Wi-Fi", "Settings saved", ...). Default on. */
bool settings_get_spoken_status(void);
esp_err_t settings_set_spoken_status(bool on);
