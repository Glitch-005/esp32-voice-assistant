// SPDX-License-Identifier: MIT
//
// Live internet radio on the speaker, for play-by-play of games ("Jarvis, open game time").
// Stations come from Radio Browser (radio-browser.info), a free community directory;
// MP3 and AAC streams are played (HLS and others can't be). "Jarvis" stops it.
#pragma once
#include <stdbool.h>
#include "esp_err.h"
#include "media_logic.h"

typedef struct {
    char identifier[96];
    char title[128];
    char creator[96];
} media_track_t;

esp_err_t media_init(void);
/** Look up stations by name or call sign (e.g. "WFAN", "BBC Radio 5 Live"). Blocks (HTTPS). */
int media_find_stations(const char *query, media_station_t *out, int max);
/** Look up music stations by genre tag (e.g. "jazz", "classical", "lofi", "80s"). Blocks. */
int media_find_genre(const char *genre, media_station_t *out, int max);
/** Search public-domain / CC0 Internet Archive audio items. */
int media_find_tracks(const char *query, media_track_t *out, int max);
/** Resolve a selected item to a supported direct MP3 stream after license verification. */
esp_err_t media_select_track(const char *identifier, const char *title);
/** Choose a station from a search (its uuid) to play next; checks it has a stream. Blocks. */
esp_err_t media_select(const char *uuid, const char *name);
/** Start the chosen station (after the conversation has closed). Returns at once. */
bool media_start_selected(void);
void media_stop(void);
bool media_playing(void);
/** Plain-language status for diagnostics ("Playing WXYZ 660 Sports", "stopped", why it failed). */
const char *media_status(void);
