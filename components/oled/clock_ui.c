// SPDX-License-Identifier: MIT
// Clock layout adapted from the SquareLine Studio SSD1306 clock UI
// by Avinashee Tech (LVGL 8.3.11 project).
#include <stdbool.h>
#include <stdio.h>
#include <time.h>
#include "lvgl.h"
#include "settings.h"

static lv_obj_t *s_hour;
static lv_obj_t *s_minute;
static lv_obj_t *s_second;
static lv_obj_t *s_date;

static lv_obj_t *make_panel(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *panel = lv_obj_create(parent);
    lv_obj_set_size(panel, w, h);
    lv_obj_set_pos(panel, x, y);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_radius(panel, 0, LV_PART_MAIN);
    lv_obj_set_style_border_color(panel, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_border_opa(panel, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(panel, 1, LV_PART_MAIN);
    lv_obj_set_style_bg_color(panel, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_pad_all(panel, 0, LV_PART_MAIN);
    return panel;
}

static lv_obj_t *make_center_label(lv_obj_t *parent, const char *initial)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, initial);
    lv_obj_center(label);
    lv_obj_set_style_text_color(label, lv_color_black(), LV_PART_MAIN);
    return label;
}

static void update_clock(lv_timer_t *timer)
{
    (void)timer;
    time_t now = time(NULL);
    struct tm tm_now = {0};
    if (now <= 1600000000 || !localtime_r(&now, &tm_now)) {
        lv_label_set_text(s_hour, "--");
        lv_label_set_text(s_minute, "--");
        lv_label_set_text(s_second, "--");
        lv_label_set_text(s_date, "Waiting for time sync");
        return;
    }

    int hour = tm_now.tm_hour;
    bool use_24h = settings_get_24_hour_clock();
    const char *suffix = "";
    if (!use_24h) {
        suffix = hour < 12 ? " AM" : " PM";
        hour %= 12;
        if (hour == 0) hour = 12;
    }

    lv_label_set_text_fmt(s_hour, "%02d", hour);
    lv_label_set_text_fmt(s_minute, "%02d", tm_now.tm_min);
    lv_label_set_text_fmt(s_second, "%02d", tm_now.tm_sec);

    char date[32];
    snprintf(date, sizeof(date), "%s %02d/%02d/%02d%s",
             (const char *[]){"Sun","Mon","Tue","Wed","Thu","Fri","Sat"}[tm_now.tm_wday],
             tm_now.tm_mday, tm_now.tm_mon + 1,
             (tm_now.tm_year + 1900) % 100, suffix);
    lv_label_set_text(s_date, date);
}

void clock_ui_init(void)
{
    lv_obj_t *screen = lv_scr_act();
    lv_obj_set_style_bg_color(screen, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *date_panel = make_panel(screen, 4, 5, 120, 19);
    s_date = make_center_label(date_panel, "Waiting for time sync");

    lv_obj_t *hour_panel = make_panel(screen, 8, 32, 31, 27);
    lv_obj_t *minute_panel = make_panel(screen, 49, 32, 31, 27);
    lv_obj_t *second_panel = make_panel(screen, 90, 32, 31, 27);
    s_hour = make_center_label(hour_panel, "--");
    s_minute = make_center_label(minute_panel, "--");
    s_second = make_center_label(second_panel, "--");

    update_clock(NULL);
    lv_timer_create(update_clock, 1000, NULL);
}
