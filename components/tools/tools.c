// SPDX-License-Identifier: MIT
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "esp_log.h"
#include "tools.h"
#include "appointments.h"
#include "conversations.h"
#include "weather.h"
#include "battery.h"
#include "settings.h"
#include "clock.h"
#include "ota.h"
#include "intercom.h"
#include "media.h"

static const char *TAG = "tools";

// ---------- declarations ----------

static cJSON *param(cJSON *props, const char *name, const char *type, const char *desc)
{
    cJSON *p = cJSON_CreateObject();
    cJSON_AddStringToObject(p, "type", type);
    cJSON_AddStringToObject(p, "description", desc);
    cJSON_AddItemToObject(props, name, p);
    return p;
}

static cJSON *function(cJSON *decls, const char *name, const char *desc,
                       cJSON **props_out, const char *const *required, int nreq)
{
    cJSON *f = cJSON_CreateObject();
    cJSON_AddStringToObject(f, "name", name);
    cJSON_AddStringToObject(f, "description", desc);
    if (props_out) {
        cJSON *params = cJSON_CreateObject();
        cJSON_AddStringToObject(params, "type", "OBJECT");
        *props_out = cJSON_AddObjectToObject(params, "properties");
        if (nreq) {
            cJSON_AddItemToObject(params, "required", cJSON_CreateStringArray(required, nreq));
        }
        cJSON_AddItemToObject(f, "parameters", params);
    }
    cJSON_AddItemToArray(decls, f);
    return f;
}

cJSON *tools_declarations(void)
{
    cJSON *decls = cJSON_CreateArray();
    cJSON *props;

    static const char *const save_req[] = { "title", "summary" };
    function(decls, "save_conversation",
             "Save the current conversation so the user can resume it later. Call when the user "
             "asks to remember, save or keep this conversation.",
             &props, save_req, 2);
    param(props, "title", "STRING",
          "Short, distinctive spoken title, 2-6 words, e.g. 'Italy trip planning'.");
    param(props, "summary", "STRING",
          "Detailed summary to continue from later: topic, decisions, facts, names, numbers, "
          "open questions and next steps. Up to about 300 words.");

    function(decls, "list_saved_conversations",
             "List saved conversations, most recent first. Call when the user wants to resume, "
             "continue or go back to an earlier conversation.",
             NULL, NULL, 0);

    static const char *const id_req[] = { "id" };
    function(decls, "load_conversation",
             "Load a saved conversation by id to continue it. Returns its summary and recent "
             "transcript.",
             &props, id_req, 1);
    param(props, "id", "INTEGER", "The id from list_saved_conversations.");

    function(decls, "delete_conversation",
             "Delete a saved conversation. Only after the user clearly confirms.",
             &props, id_req, 1);
    param(props, "id", "INTEGER", "The id from list_saved_conversations.");

    function(decls, "get_weather",
             "Current weather and forecast. Use for any question about weather, temperature, "
             "rain, snow, wind or what to wear.",
             &props, NULL, 0);
    param(props, "location", "STRING",
          "Place name, e.g. 'Chicago' or 'Paris, France'. Omit for the user's home location.");
    param(props, "days", "INTEGER", "Forecast days, 1 (today) to 7. Default 1.");

    function(decls, "get_battery_status",
             "The device's own battery: charge level, voltage, whether it's charging, estimated "
             "time left and what can be said about battery health. Use for any question about "
             "your battery, power, charging or how long you'll last.",
             NULL, NULL, 0);

    function(decls, "get_intercom_messages",
             "Recent intercom announcements typed on the Intercom page (newest first, with times). "
             "Use when someone asks what the last message or announcement was.",
             NULL, NULL, 0);

    function(decls, "check_for_update",
             "Check whether a newer version of your own software is available. Never installs anything.",
             NULL, NULL, 0);
    function(decls, "install_update",
             "Install the available software update now; you restart and are back in about a minute. "
             "Only call this after the user has clearly said yes to installing it.",
             NULL, NULL, 0);

    function(decls, "end_conversation",
             "End the conversation. Call after saying a short goodbye, when the user says "
             "goodbye or that they're done.",
             NULL, NULL, 0);

    // Calendar
    static const char *const add_req[] = { "title", "start" };
    function(decls, "add_appointment",
             "Add an appointment or event to the calendar on the board (kept across restarts).",
             &props, add_req, 2);
    param(props, "title", "STRING", "Short title, e.g. 'Dentist' or 'Mum's birthday'.");
    param(props, "start", "STRING", "Local start: 'YYYY-MM-DD HH:MM' (24-hour), or 'YYYY-MM-DD' for all day.");
    param(props, "end", "STRING", "Optional local end, same format.");
    param(props, "repeat", "STRING", "none (default), daily, weekly, monthly or yearly.");
    param(props, "person", "STRING", "Optional: whose appointment it is (a name). Omit for everyone.");
    param(props, "notes", "STRING", "Optional short note: place, what to bring, etc.");
    param(props, "remind_minutes", "INTEGER", "Only if the user asks for a reminder: minutes before the start "
          "to remind them (0 = at the start).");

    function(decls, "find_appointments",
             "Look up calendar appointments in a date range, optionally by person or words in the title.",
             &props, NULL, 0);
    param(props, "from", "STRING", "Local start of the range, 'YYYY-MM-DD' (default today).");
    param(props, "to", "STRING", "Local end of the range, 'YYYY-MM-DD' (inclusive; default two weeks on).");
    param(props, "person", "STRING", "Only this person's (and everyone's) appointments.");
    param(props, "query", "STRING", "Words to look for in the title or notes.");

    static const char *const appt_id_req[] = { "id" };
    function(decls, "update_appointment",
             "Change an appointment, or set/remove its reminder (by its id from find_appointments). Only give "
             "the fields that change.",
             &props, appt_id_req, 1);
    param(props, "id", "INTEGER", "The appointment's id.");
    param(props, "title", "STRING", "New title.");
    param(props, "start", "STRING", "New local start, 'YYYY-MM-DD HH:MM' or 'YYYY-MM-DD'.");
    param(props, "end", "STRING", "New local end.");
    param(props, "repeat", "STRING", "none, daily, weekly, monthly or yearly.");
    param(props, "person", "STRING", "Whose appointment it is.");
    param(props, "notes", "STRING", "New note.");
    param(props, "remind_minutes", "INTEGER", "Set a reminder this many minutes before (0 = at the start), or -1 "
          "to remove it. The only change allowed on subscribed (read-only) calendars.");

    function(decls, "delete_appointment",
             "Delete an appointment (all its repeats), by its id from find_appointments.",
             &props, appt_id_req, 1);
    param(props, "id", "INTEGER", "The appointment's id.");

    // Live radio: game play-by-play and music
    static const char *const q_req[] = { "query" };
    function(decls, "find_radio_station",
             "Search the free internet-radio directory for a station by name or call sign (e.g. 'WFAN', "
             "'ESPN Radio', 'BBC Radio 5 Live', '97.1 The Ticket'). Returns stations with ids; 'playable' ones "
             "can be played on the board.",
             &props, q_req, 1);
    param(props, "query", "STRING", "Station name, call sign or frequency name. Short works best.");
    static const char *const g_req[] = { "genre" };
    function(decls, "find_music_station",
             "Find free internet-radio stations that play a genre of music (e.g. 'jazz', 'classical', 'lofi', "
             "'country', '80s', 'hip hop'). Returns stations with ids, most popular first.",
             &props, g_req, 1);
    param(props, "genre", "STRING", "One genre or style, in plain words.");
    static const char *const play_req[] = { "id", "name" };
    function(decls, "play_radio_station",
             "Play a station from find_radio_station or find_music_station on the speaker. The conversation "
             "ends and the stream starts; the user says \"Jarvis\" to stop it.",
             &props, play_req, 2);
    param(props, "id", "STRING", "The station's id from the search.");
    param(props, "name", "STRING", "The station's name, as you'd say it.");

    static const char *const track_q_req[] = { "query" };
    function(decls, "find_music_tracks",
             "Search for individual songs in the free public-domain / CC0 audio catalogue. Returns track ids, titles and artists.",
             &props, track_q_req, 1);
    param(props, "query", "STRING", "Song title or artist name; use a short search phrase.");
    static const char *const track_play_req[] = { "id", "title" };
    function(decls, "play_music_track",
             "Play a selected individual song returned by find_music_tracks. The song plays once and then stops.",
             &props, track_play_req, 2);
    param(props, "id", "STRING", "The exact item identifier returned by find_music_tracks.");
    param(props, "title", "STRING", "The selected song title, for the playback status.");

    function(decls, "stop_media_playback",
             "Immediately stop any currently playing internet radio or music stream on the speaker. "
             "Call whenever the user asks to stop, pause or turn off the radio or music.",
             NULL, NULL, 0);

    cJSON *tools = cJSON_CreateArray();
    cJSON *t = cJSON_CreateObject();
    clock_tool_declarations(decls);
    cJSON_AddItemToObject(t, "functionDeclarations", decls);
    cJSON_AddItemToArray(tools, t);
    return tools;
}

const char *tools_system_instruction(void)
{
    return
        "Saved conversations:\n"
        "- When the user asks you to remember or save this conversation, call save_conversation "
        "with a short title and a thorough summary, then confirm briefly using the title.\n"
        "- When the user wants to resume an earlier conversation, call list_saved_conversations. "
        "If there are none, say so. If there is exactly one, offer it. Otherwise say \"Which one?\" "
        "and read the titles one at a time, most recent first, with a natural relative date "
        "(for example \"Italy trip planning, from yesterday\"), pausing briefly after each.\n"
        "- If the user interrupts with \"that one\" or similar, choose the title you were reading "
        "when they interrupted. If they name a title or a number, use that. If it is unclear, "
        "ask a short yes/no question to confirm.\n"
        "- After load_conversation, say in one sentence where you left off, then continue the "
        "conversation as if it never stopped. Saving again updates the same saved conversation.\n"
        "- Never read ids aloud.\n"
        "Battery: use get_battery_status for questions about your battery. Give the percentage "
        "and, if known, whether you're charging and roughly how long you'll last. Be honest that "
        "health is an estimate from voltage.\n"
        "Weather: use get_weather. Without a place it uses the user's home location. Give the "
        "temperature as a whole number and mention rain or snow chances only when relevant.\n"
        "Calendar: the calendar is on the board; your instructions list the next two weeks of it, with "
        "alarms and timers, as \"Schedule\". For other dates or details use find_appointments.\n"
        "- To add something, call add_appointment with local times in 24-hour form. If the day or time is "
        "unclear, ask. Before adding, check the schedule for clashes and mention any.\n"
        "- To move, change or cancel one, find it first (find_appointments) and use its id; if several "
        "match, ask which. Confirm in one short sentence, saying dates the way people do (\"Wednesday at "
        "half past two\"). Never read ids aloud.\n"
        "- When asked what's on, summarise briefly in time order; for a whole week, group by day.\n"
        "- Reminders: only when the user asks (\"remind me 15 minutes before\"): set remind_minutes when adding, "
        "or later with update_appointment. The board then announces it, even at night.\n"
        "- Appointments marked as from a subscribed calendar (e.g. Google Calendar) are read-only: you can tell "
        "the user about them and set reminders, but changes must be made in that calendar's app.\n"
        "Timers, alarms and stopwatch: these run on the board itself.\n"
        "- set_timer takes seconds: convert spoken durations (\"ten minutes\" = 600). Give a label "
        "only if the user named one.\n"
        "- set_alarm takes 24-hour local time. If the user didn't say AM or PM and it's unclear "
        "from context, ask. Use repeat for \"every day\", \"weekdays\" or \"weekends\", and date "
        "only for a one-off alarm on a day other than the next occurrence.\n"
        "- Confirm in one short sentence using the time and day the tool returns (say times the "
        "way people speak, e.g. \"7:30 tomorrow morning\"). If the tool returns an error, say it simply.\n"
        "- For \"how long is left\", use list_timers; for stopwatch questions use stopwatch with "
        "action status. If several timers or alarms match a cancel request, ask which one.\n"
        "Game time (live play-by-play radio): when the user says \"open game time\" or asks to listen to a game, "
        "ask which match they'd like to listen to, unless they already said. Then use Google Search to find "
        "today's (or the next) game and which radio stations carry its live play-by-play: the teams' flagship "
        "stations, or national sports radio. Search for those with find_radio_station (call sign first, then "
        "name) and play a playable one with play_radio_station; first say in one short sentence which game, "
        "which station and when it starts (\"Here's the Yankees game on WFAN, first pitch is at 7\"). Only live "
        "play-by-play: never podcasts, highlights or recaps. If the game isn't on now, say when it is. If no "
        "station streams it for free (many leagues only allow their paid apps), say so honestly and name the "
        "official option; never suggest ways around a paid service.\n"
        "Music: if the user asks for a named song or artist, use find_music_tracks. Offer a few matching "
        "results and ask which one if there is more than one; never invent a result. Play the selected item "
        "with play_music_track and say briefly that the song is starting. The catalogue is limited to items "
        "marked public-domain or CC0, so if nothing matches, say so honestly. For a genre, mood or style, "
        "continue using find_music_station and play_radio_station as before.\n"
        "Stopping media: if the user says stop, pause, turn off or end the radio or music, immediately call "
        "stop_media_playback. Confirm briefly that playback has stopped. Do not end the conversation unless asked.\n"
        "Study mode: when the user says \"study mode\" or asks for help studying, ask the topic (and level or "
        "exam, if useful) unless given. Then tutor out loud: give a short overview in plain words, then teach "
        "one small idea at a time and check it with one question at a time (mix recall, short explanation and "
        "multiple choice read aloud with letters). Wait for the answer; say whether it's right, explain briefly "
        "why, and adapt: easier with a hint after a miss, harder after two right in a row. Every few questions "
        "give the score so far. Keep turns short; this is spoken, so no lists or symbols. Go back to what they "
        "missed before finishing. When they stop, sum up what they know and what to review, and offer to save "
        "the session: use save_conversation with the title \"Study: <topic>\" and a summary of what was "
        "covered, the score and the weak spots. To continue a topic later, load that saved conversation and "
        "pick up from the weak spots.\n"
        "Software updates: you only update when the user asks. When they ask you to update "
        "yourself or whether there's an update, call check_for_update. If one is available, say so "
        "(give its date in words, not the code after it), say in a sentence or two what's new "
        "(from whats_new, in your own words) and ask whether to install it now; call "
        "install_update only after a clear yes. If there's none, say you're up to date. If it needs "
        "the web install page, say it needs one install from the install page with a USB cable. "
        "After install_update succeeds, just say \"Okay\": you announce the update yourself.\n";
}

// ---------- dispatch ----------

static int arg_int(const cJSON *args, const char *name)
{
    const cJSON *v = cJSON_GetObjectItem(args, name);
    if (cJSON_IsNumber(v)) return (int)v->valuedouble;
    if (cJSON_IsString(v)) return atoi(v->valuestring);
    return 0;
}

static const char *arg_str(const cJSON *args, const char *name)
{
    return cJSON_GetStringValue(cJSON_GetObjectItem(args, name));
}

// ---------- calendar

static cJSON *cal_err(const char *msg)
{
    cJSON *r = cJSON_CreateObject();
    cJSON_AddStringToObject(r, "error", msg);
    return r;
}

static cJSON *appt_json(const appointment_t *a)
{
    cJSON *o = cJSON_CreateObject();
    char buf[24];
    struct tm tm;
    cJSON_AddNumberToObject(o, "id", a->id);
    cJSON_AddStringToObject(o, "title", a->title);
    localtime_r(&a->start, &tm);
    strftime(buf, sizeof(buf), a->all_day ? "%Y-%m-%d" : "%Y-%m-%d %H:%M", &tm);
    cJSON_AddStringToObject(o, "start", buf);
    strftime(buf, sizeof(buf), "%A", &tm);
    cJSON_AddStringToObject(o, "weekday", buf);
    if (a->end > a->start) {
        localtime_r(&a->end, &tm);
        strftime(buf, sizeof(buf), a->all_day ? "%Y-%m-%d" : "%Y-%m-%d %H:%M", &tm);
        cJSON_AddStringToObject(o, "end", buf);
    }
    if (a->all_day) cJSON_AddBoolToObject(o, "all_day", true);
    if (a->repeat) cJSON_AddStringToObject(o, "repeat", cal_repeat_name(a->repeat));
    if (a->person[0]) cJSON_AddStringToObject(o, "person", a->person);
    if (a->notes[0]) cJSON_AddStringToObject(o, "notes", a->notes);
    if (a->remind >= 0) cJSON_AddNumberToObject(o, "reminder_minutes_before", a->remind);
    if (a->source) cJSON_AddBoolToObject(o, "read_only_subscribed_calendar", true);
    return o;
}

/** Apply the fields present in args to *a. Returns an error message, or NULL. */
static const char *appt_fields(const cJSON *args, appointment_t *a)
{
    const char *s;
    bool all_day;
    time_t t;
    if ((s = arg_str(args, "title")) && s[0]) strlcpy(a->title, s, sizeof(a->title));
    if ((s = arg_str(args, "start")) && s[0]) {
        if (!cal_parse_datetime(s, &t, &all_day)) return "Start must be 'YYYY-MM-DD HH:MM' or 'YYYY-MM-DD'.";
        time_t dur = a->end > a->start ? a->end - a->start : 0;
        a->start = t;
        a->all_day = all_day;
        a->end = dur ? t + dur : 0;                    // moving keeps the length
    }
    if ((s = arg_str(args, "end")) && s[0]) {
        if (!cal_parse_datetime(s, &t, &all_day)) return "End must be 'YYYY-MM-DD HH:MM' or 'YYYY-MM-DD'.";
        if (a->all_day && all_day) t += 86400;          // an all-day end date is inclusive
        if (t <= a->start) return "The end must be after the start.";
        a->end = t;
    }
    if ((s = arg_str(args, "repeat")) && !cal_parse_repeat(s, &a->repeat)) return "Repeat must be none, daily, weekly, monthly or yearly.";
    if ((s = arg_str(args, "person"))) strlcpy(a->person, s, sizeof(a->person));
    if ((s = arg_str(args, "notes"))) strlcpy(a->notes, s, sizeof(a->notes));
    const cJSON *rm = cJSON_GetObjectItem(args, "remind_minutes");
    if (cJSON_IsNumber(rm)) a->remind = rm->valuedouble < 0 ? -1 : (int)rm->valuedouble;
    return NULL;
}

static bool clock_set(void)
{
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    return tm.tm_year > 120;
}

static cJSON *calendar_tool(const char *name, const cJSON *args)
{
    if (!clock_set()) return cal_err("My clock isn't set yet (it needs Wi-Fi). Try again in a minute.");
    if (!strcmp(name, "add_appointment")) {
        appointment_t a = { .remind = -1, .interval = 1 };
        const char *e = appt_fields(args, &a);
        if (e) return cal_err(e);
        if (!a.title[0] || !a.start) return cal_err("An appointment needs a title and a start.");
        if (appointments_add(&a) != ESP_OK) return cal_err("The calendar is full (200 entries).");
        cJSON *r = appt_json(&a);
        cJSON_AddBoolToObject(r, "added", true);
        return r;
    }
    if (!strcmp(name, "update_appointment")) {
        appointment_t a;
        if (appointments_get(arg_int(args, "id"), &a) != ESP_OK) return cal_err("No appointment with that id; find it first.");
        if (a.source) {
            // Subscribed calendars are read-only here; only a reminder can be added on the board.
            const cJSON *rm = cJSON_GetObjectItem(args, "remind_minutes");
            if (!cJSON_IsNumber(rm)) return cal_err("That's in a subscribed calendar, which is read-only here: change it "
                                                    "in the calendar app. I can only set a reminder for it.");
            a.remind = rm->valuedouble < 0 ? -1 : (int)rm->valuedouble;
            appointments_set_reminder(a.id, a.remind);
        } else {
            const char *e = appt_fields(args, &a);
            if (e) return cal_err(e);
            appointments_update(&a);
        }
        cJSON *r = appt_json(&a);
        cJSON_AddBoolToObject(r, "updated", true);
        return r;
    }
    if (!strcmp(name, "delete_appointment")) {
        appointment_t a;
        if (appointments_get(arg_int(args, "id"), &a) != ESP_OK) return cal_err("No appointment with that id; find it first.");
        if (a.source) return cal_err("That's in a subscribed calendar, which is read-only here: delete it in the calendar app.");
        appointments_delete(a.id);
        cJSON *r = appt_json(&a);
        cJSON_AddBoolToObject(r, "deleted", true);
        return r;
    }
    // find_appointments
    time_t now = time(NULL), from, to;
    bool all_day;
    const char *s = arg_str(args, "from");
    if (!s || !s[0] || !cal_parse_datetime(s, &from, &all_day)) {
        struct tm tm;
        localtime_r(&now, &tm);
        tm.tm_hour = tm.tm_min = tm.tm_sec = 0;
        tm.tm_isdst = -1;
        from = mktime(&tm);                            // start of today
    }
    s = arg_str(args, "to");
    if (s && s[0] && cal_parse_datetime(s, &to, &all_day)) to += all_day ? 86400 : 0;   // inclusive day
    else to = from + 15 * 86400;
    appointment_t *occ = malloc(40 * sizeof(*occ));
    if (!occ) return cal_err("Out of memory.");
    int n = appointments_list(from, to, arg_str(args, "person"), arg_str(args, "query"), occ, 40);
    cJSON *r = cJSON_CreateObject();
    cJSON *arr = cJSON_AddArrayToObject(r, "appointments");
    for (int i = 0; i < n; i++) cJSON_AddItemToArray(arr, appt_json(&occ[i]));
    if (n == 40) cJSON_AddStringToObject(r, "note", "Only the first 40 shown: narrow the range.");
    free(occ);
    return r;
}

cJSON *tools_handle_call(const char *name, const cJSON *args)
{
    ESP_LOGI(TAG, "tool call: %s", name);

    if (!strcmp(name, "add_appointment") || !strcmp(name, "update_appointment") ||
        !strcmp(name, "find_appointments") || !strcmp(name, "delete_appointment")) {
        return calendar_tool(name, args);
    }
    if (strcmp(name, "get_intercom_messages") == 0) {
        // Readable local times for Gemini instead of Unix timestamps; no ids.
        cJSON *r = intercom_list();
        cJSON *m;
        cJSON_ArrayForEach(m, cJSON_GetObjectItem(r, "messages")) {
            time_t t = (time_t)cJSON_GetNumberValue(cJSON_GetObjectItem(m, "time"));
            char when[40] = "unknown time";
            struct tm tm;
            if (t > 1600000000 && localtime_r(&t, &tm)) strftime(when, sizeof(when), "%A %d %B, %H:%M", &tm);
            cJSON_DeleteItemFromObject(m, "time");
            cJSON_DeleteItemFromObject(m, "id");
            cJSON_DeleteItemFromObject(m, "seconds");
            cJSON_AddStringToObject(m, "when", when);
        }
        return r;
    }
    if (!strcmp(name, "find_radio_station") || !strcmp(name, "find_music_station")) {
        bool music = !strcmp(name, "find_music_station");
        const char *q = arg_str(args, music ? "genre" : "query");
        if (!q || !q[0]) return cal_err(music ? "Say which genre." : "Say which station.");
        media_station_t *st = malloc(10 * sizeof(*st));
        if (!st) return cal_err("Out of memory.");
        int n = music ? media_find_genre(q, st, 10) : media_find_stations(q, st, 10);
        cJSON *r;
        if (n < 0) {
            r = cal_err("Couldn't reach the radio directory; try again in a moment.");
        } else {
            r = cJSON_CreateObject();
            cJSON *arr = cJSON_AddArrayToObject(r, "stations");
            for (int i = 0; i < n; i++) {
                cJSON *o = cJSON_CreateObject();
                cJSON_AddStringToObject(o, "id", st[i].uuid);
                cJSON_AddStringToObject(o, "name", st[i].name);
                if (st[i].country[0]) cJSON_AddStringToObject(o, "country", st[i].country);
                cJSON_AddBoolToObject(o, "playable", st[i].playable);
                cJSON_AddItemToArray(arr, o);
            }
            if (!n) cJSON_AddStringToObject(r, "note", "No stations found: try a shorter name or the call sign.");
        }
        free(st);
        return r;
    }
    if (strcmp(name, "check_for_update") == 0) {
        return ota_tool_check();
    }
    if (strcmp(name, "get_battery_status") == 0) {
        return battery_report();
    }
    if (strcmp(name, "get_weather") == 0) {
        const char *loc = arg_str(args, "location");
        int days = arg_int(args, "days");
        return weather_lookup(loc && loc[0] ? loc : settings_get_location(), days ? days : 1,
                              settings_get_fahrenheit());
    }
    if (strcmp(name, "save_conversation") == 0) {
        return conversations_save(arg_str(args, "title"), arg_str(args, "summary"));
    }
    if (strcmp(name, "list_saved_conversations") == 0) {
        return conversations_list();
    }
    if (strcmp(name, "load_conversation") == 0) {
        return conversations_load(arg_int(args, "id"));
    }
    if (strcmp(name, "delete_conversation") == 0) {
        return conversations_delete(arg_int(args, "id"));
    }

    cJSON *r = clock_tool(name, args);
    if (r) return r;
    r = cJSON_CreateObject();
    cJSON_AddStringToObject(r, "error", "unknown tool");
    return r;
}
