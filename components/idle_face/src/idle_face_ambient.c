/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file idle_face_ambient.c
 * @brief Minimalist ambient info layer (clock, Pomodoro companion bar, weather,
 *        todo summary), burn-in micro-drift, circadian rhythm, and weather lines.
 */

#include "idle_face_priv.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_random.h"
#include "focus_service.h"
#include "todo_manager.h"
#include "ui_core.h"
#include "ui_theme.h"
#include "weather_service.h"

#define AMBIENT_REFRESH_MS          1000
#define AMBIENT_DRIFT_MS            60000
#define AMBIENT_RAIN_CNT            4
#define AMBIENT_BAR_W               360
#define AMBIENT_BAR_H               4

typedef struct {
    lv_obj_t *info_box;
    lv_obj_t *focus_bg;
    lv_obj_t *focus_fill;
    lv_obj_t *focus_lbl;
    lv_obj_t *clock_lbl;
    lv_obj_t *weather_lbl;
    lv_obj_t *todo_lbl;
    lv_obj_t *rain[AMBIENT_RAIN_CNT];

    /* Caches for strict dirty checking */
    bool focus_hidden;
    int32_t focus_fill_w;
    lv_color_t focus_color;
    char focus_text[96];

    bool clock_hidden;
    int32_t clock_y;
    char clock_text[48];

    bool dash_hidden;
    char weather_text[64];
    char todo_text[64];
    lv_color_t muted_color;

    /* Burn-in drift */
    uint32_t next_drift_ms;
    int32_t drift_x;
    int32_t drift_y;

    /* Periodic 1Hz state cache */
    uint32_t last_poll_ms;
    bool focus_active;
    bool focus_break;
    int weather_code;
    uint32_t cached_todo_ver;
    bool todo_all_done;
    bool todo_has_overdue;
    char todo_summary[64];

    /* Morning wake tracker (day-of-year) */
    int last_morning_yday;
    float drowsy_bias;

    /* Eye Y offset smoothing */
    float y_offset_cur;

    /* Rain/snow line points */
    lv_point_precise_t rain_pts[AMBIENT_RAIN_CNT][2];
    float rain_x[AMBIENT_RAIN_CNT];
    float rain_y[AMBIENT_RAIN_CNT];
    float rain_speed[AMBIENT_RAIN_CNT];
    bool rain_hidden;
    uint32_t next_thunder_ms;
} ambient_ctx_t;

static ambient_ctx_t s_amb = {
    .last_morning_yday = -1,
};

static bool is_rain_code(int code)
{
    return (code >= 51 && code <= 67) || (code >= 80 && code <= 82) || (code >= 95 && code <= 99);
}

static bool is_snow_code(int code)
{
    return (code >= 71 && code <= 77) || (code >= 85 && code <= 86);
}

static void refresh_todo_cache(void)
{
    const uint32_t ver = todo_version();
    if (s_amb.cached_todo_ver == ver && s_amb.todo_summary[0] != '\0') {
        return;
    }
    s_amb.cached_todo_ver = ver;

    todo_stats_t stats = { 0 };
    (void)todo_stats(&stats);
    const size_t open_cnt = (stats.total > stats.done) ? (stats.total - stats.done) : 0;
    s_amb.todo_all_done = (stats.total > 0 && open_cnt == 0);
    s_amb.todo_has_overdue = false;

    if (open_cnt == 0) {
        snprintf(s_amb.todo_summary, sizeof(s_amb.todo_summary),
                 stats.total > 0 ? "今日待办已清空" : "暂无待办");
        return;
    }

    todo_item_t *items = NULL;
    size_t count = 0;
    size_t overdue_cnt = 0;
    char next_title[32] = { 0 };

    if (todo_list_filtered(TODO_FILTER_OPEN, &items, &count) == ESP_OK && items != NULL) {
        for (size_t i = 0; i < count; i++) {
            if (todo_due_bucket(items[i].due_ts) == TODO_DUE_OVERDUE) {
                overdue_cnt++;
            }
            if (next_title[0] == '\0' && items[i].title[0] != '\0') {
                snprintf(next_title, sizeof(next_title), "%.28s", items[i].title);
            }
        }
        todo_free_list(items);
    }

    s_amb.todo_has_overdue = (overdue_cnt > 0);
    if (overdue_cnt > 0) {
        snprintf(s_amb.todo_summary, sizeof(s_amb.todo_summary),
                 "待办 %u · 逾期 %u", (unsigned)open_cnt, (unsigned)overdue_cnt);
    } else if (next_title[0] != '\0') {
        snprintf(s_amb.todo_summary, sizeof(s_amb.todo_summary),
                 "待办 %u · %s", (unsigned)open_cnt, next_title);
    } else {
        snprintf(s_amb.todo_summary, sizeof(s_amb.todo_summary),
                 "待办 %u 项", (unsigned)open_cnt);
    }
}

static void refresh_1hz_data(uint32_t now_ms, lv_color_t fg_color)
{
    const idle_face_cfg_t *cfg = idle_face_cfg();
    const bool hide_all = idle_face_voice_is_active();

    /* 1. Focus companion */
    focus_snapshot_t fs = { 0 };
    const bool f_act = focus_is_active() && (focus_get_snapshot(&fs) == ESP_OK);
    s_amb.focus_active = f_act;
    s_amb.focus_break = f_act && (fs.phase == FOCUS_PHASE_BREAK);

    const bool show_focus = f_act && !hide_all;
    if (s_amb.focus_hidden != !show_focus) {
        if (show_focus) {
            lv_obj_remove_flag(s_amb.focus_bg, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(s_amb.focus_lbl, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_amb.focus_bg, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_amb.focus_lbl, LV_OBJ_FLAG_HIDDEN);
        }
        s_amb.focus_hidden = !show_focus;
    }

    if (show_focus) {
        const uint32_t tot = (fs.total_sec > 0) ? fs.total_sec : 1;
        uint32_t elapsed = (fs.total_sec > fs.remaining_sec) ? (fs.total_sec - fs.remaining_sec) : 0;
        int32_t fw = (int32_t)((elapsed * AMBIENT_BAR_W) / tot);
        if (fw < 4) fw = 4;
        if (fw > AMBIENT_BAR_W) fw = AMBIENT_BAR_W;

        if (s_amb.focus_fill_w != fw) {
            lv_obj_set_width(s_amb.focus_fill, fw);
            s_amb.focus_fill_w = fw;
        }
        if (!lv_color_eq(s_amb.focus_color, fg_color)) {
            lv_obj_set_style_bg_color(s_amb.focus_fill, fg_color, 0);
            lv_obj_set_style_text_color(s_amb.focus_lbl, fg_color, 0);
            s_amb.focus_color = fg_color;
        }

        const unsigned mm = (unsigned)(fs.remaining_sec / 60u);
        const unsigned ss = (unsigned)(fs.remaining_sec % 60u);
        const char *phase_str = (fs.phase == FOCUS_PHASE_BREAK) ? "休息" : "专注";
        const char *pause_str = (fs.state == FOCUS_STATE_PAUSED) ? " (暂停)" : "";
        char buf[96];
        if (fs.label[0] != '\0') {
            snprintf(buf, sizeof(buf), "%s %02u:%02u%s · %.32s",
                     phase_str, mm, ss, pause_str, fs.label);
        } else {
            snprintf(buf, sizeof(buf), "%s %02u:%02u%s",
                     phase_str, mm, ss, pause_str);
        }
        if (strcmp(s_amb.focus_text, buf) != 0) {
            snprintf(s_amb.focus_text, sizeof(s_amb.focus_text), "%s", buf);
            lv_label_set_text(s_amb.focus_lbl, s_amb.focus_text);
        }
    }

    /* 2. Clock + Date + Circadian */
    static const char *const k_wday[] = { "周日", "周一", "周二", "周三", "周四", "周五", "周六" };
    char clk_buf[48];
    if (sys_time_synced()) {
        time_t t = sys_time_ts();
        struct tm tm_now = { 0 };
        localtime_r(&t, &tm_now);
        snprintf(clk_buf, sizeof(clk_buf), "%02d:%02d   %02d月%02d日 %s",
                 tm_now.tm_hour, tm_now.tm_min,
                 tm_now.tm_mon + 1, tm_now.tm_mday,
                 k_wday[tm_now.tm_wday % 7]);

        const int mins = tm_now.tm_hour * 60 + tm_now.tm_min;
        const bool night_hours = ui_night_mode_is_quiet() || (mins >= 23 * 60 || mins < 6 * 60 + 30);
        s_amb.drowsy_bias = night_hours ? 0.35f : 0.0f;
    } else {
        snprintf(clk_buf, sizeof(clk_buf), "--:--   未校时");
        s_amb.drowsy_bias = ui_night_mode_is_quiet() ? 0.35f : 0.0f;
    }

    const bool show_clock = (cfg->info_mode >= IDLE_INFO_CLOCK) && !cfg->hide_time && !hide_all;
    if (s_amb.clock_hidden != !show_clock) {
        if (show_clock) {
            lv_obj_remove_flag(s_amb.clock_lbl, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_amb.clock_lbl, LV_OBJ_FLAG_HIDDEN);
        }
        s_amb.clock_hidden = !show_clock;
    }
    if (show_clock) {
        const int32_t want_cy = show_focus ? -12 : -28;
        if (s_amb.clock_y != want_cy) {
            lv_obj_align(s_amb.clock_lbl, LV_ALIGN_BOTTOM_MID, 0, want_cy);
            s_amb.clock_y = want_cy;
        }
        if (strcmp(s_amb.clock_text, clk_buf) != 0) {
            snprintf(s_amb.clock_text, sizeof(s_amb.clock_text), "%s", clk_buf);
            lv_label_set_text(s_amb.clock_lbl, s_amb.clock_text);
        }
    }

    /* 3. Weather + Todo (always cache weather_code & todo flags for semantic theme/skits) */
    weather_data_t wd = { 0 };
    if (weather_get(&wd) == ESP_OK && wd.valid) {
        s_amb.weather_code = wd.weather_code;
    } else {
        s_amb.weather_code = 0;
    }
    refresh_todo_cache();

    const bool show_dash = (cfg->info_mode == IDLE_INFO_DASHBOARD) && !hide_all;
    if (s_amb.dash_hidden != !show_dash) {
        if (show_dash) {
            lv_obj_remove_flag(s_amb.weather_lbl, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(s_amb.todo_lbl, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_amb.weather_lbl, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_amb.todo_lbl, LV_OBJ_FLAG_HIDDEN);
        }
        s_amb.dash_hidden = !show_dash;
    }

    const lv_color_t want_muted = ui_night_mode_is_quiet()
                                      ? lv_color_hex(0x52565E)
                                      : lv_color_hex(0x8C929C);
    if (!lv_color_eq(s_amb.muted_color, want_muted)) {
        lv_obj_set_style_text_color(s_amb.clock_lbl, want_muted, 0);
        lv_obj_set_style_text_color(s_amb.weather_lbl, want_muted, 0);
        lv_obj_set_style_text_color(s_amb.todo_lbl, want_muted, 0);
        s_amb.muted_color = want_muted;
    }

    if (show_dash) {
        char w_buf[64];
        if (wd.valid) {
            snprintf(w_buf, sizeof(w_buf), "%.16s %.0f° %.16s",
                     wd.city[0] ? wd.city : "本地", (double)wd.temp, wd.condition);
        } else {
            snprintf(w_buf, sizeof(w_buf), "天气未同步");
        }
        if (strcmp(s_amb.weather_text, w_buf) != 0) {
            snprintf(s_amb.weather_text, sizeof(s_amb.weather_text), "%s", w_buf);
            lv_label_set_text(s_amb.weather_lbl, s_amb.weather_text);
        }

        if (strcmp(s_amb.todo_text, s_amb.todo_summary) != 0) {
            snprintf(s_amb.todo_text, sizeof(s_amb.todo_text), "%s", s_amb.todo_summary);
            lv_label_set_text(s_amb.todo_lbl, s_amb.todo_text);
        }
    }

    /* 4. Burn-in organic micro-drift every 60 seconds */
    if (s_amb.next_drift_ms == 0 || (int32_t)(now_ms - s_amb.next_drift_ms) >= 0) {
        s_amb.next_drift_ms = now_ms + AMBIENT_DRIFT_MS;
        s_amb.drift_x = (int32_t)(esp_random() % 13u) - 6;
        s_amb.drift_y = (int32_t)(esp_random() % 9u) - 4;
        lv_obj_align(s_amb.info_box, LV_ALIGN_BOTTOM_MID, s_amb.drift_x, s_amb.drift_y);
    }
}

static void tick_weather_lines(uint32_t now_ms, lv_color_t fg_color)
{
    const bool rain = is_rain_code(s_amb.weather_code);
    const bool snow = !rain && is_snow_code(s_amb.weather_code);
    const bool show = (rain || snow) && !idle_face_voice_is_active();

    if (s_amb.rain_hidden != !show) {
        for (int i = 0; i < AMBIENT_RAIN_CNT; i++) {
            if (show) {
                lv_obj_remove_flag(s_amb.rain[i], LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(s_amb.rain[i], LV_OBJ_FLAG_HIDDEN);
            }
        }
        s_amb.rain_hidden = !show;
    }
    if (!show) {
        return;
    }

    for (int i = 0; i < AMBIENT_RAIN_CNT; i++) {
        s_amb.rain_y[i] += snow ? (s_amb.rain_speed[i] * 0.35f) : s_amb.rain_speed[i];
        s_amb.rain_x[i] += snow ? (0.4f * ((i & 1) ? 1.0f : -1.0f)) : -0.8f;
        if (s_amb.rain_y[i] > 420.0f) {
            s_amb.rain_y[i] = -20.0f;
            s_amb.rain_x[i] = (float)(80 + (esp_random() % 640u));
        }

        const int32_t len_x = snow ? 2 : -4;
        const int32_t len_y = snow ? 3 : 16;
        s_amb.rain_pts[i][0] = (lv_point_precise_t){
            .x = (lv_value_precise_t)(int32_t)s_amb.rain_x[i],
            .y = (lv_value_precise_t)(int32_t)s_amb.rain_y[i],
        };
        s_amb.rain_pts[i][1] = (lv_point_precise_t){
            .x = (lv_value_precise_t)((int32_t)s_amb.rain_x[i] + len_x),
            .y = (lv_value_precise_t)((int32_t)s_amb.rain_y[i] + len_y),
        };
        lv_line_set_points(s_amb.rain[i], s_amb.rain_pts[i], 2);
        lv_obj_set_style_line_color(s_amb.rain[i], fg_color, 0);
    }

    /* Thunderstorm occasional startled perk */
    if (s_amb.weather_code >= 95 &&
        (s_amb.next_thunder_ms == 0 || (int32_t)(now_ms - s_amb.next_thunder_ms) >= 0)) {
        if (s_amb.next_thunder_ms != 0) {
            idle_face_wake_nudge();
        }
        s_amb.next_thunder_ms = now_ms + 18000u + (esp_random() % 18000u);
    }
}

esp_err_t idle_face_ambient_attach(lv_obj_t *canvas)
{
    if (canvas == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    lv_obj_t *box = lv_obj_create(canvas);
    if (box == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, LV_PCT(100), 120);
    lv_obj_align(box, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_CLICKABLE);
    s_amb.info_box = box;

    /* Focus bar */
    lv_obj_t *fbg = lv_obj_create(box);
    if (fbg == NULL) return ESP_ERR_NO_MEM;
    lv_obj_remove_style_all(fbg);
    lv_obj_set_size(fbg, AMBIENT_BAR_W, AMBIENT_BAR_H);
    lv_obj_set_style_bg_color(fbg, lv_color_hex(0x262626), 0);
    lv_obj_set_style_bg_opa(fbg, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(fbg, LV_RADIUS_CIRCLE, 0);
    lv_obj_align(fbg, LV_ALIGN_TOP_MID, 0, 12);
    lv_obj_add_flag(fbg, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(fbg, LV_OBJ_FLAG_CLICKABLE);
    s_amb.focus_bg = fbg;

    lv_obj_t *ffill = lv_obj_create(fbg);
    if (ffill == NULL) return ESP_ERR_NO_MEM;
    lv_obj_remove_style_all(ffill);
    lv_obj_set_size(ffill, 4, AMBIENT_BAR_H);
    lv_obj_set_style_bg_color(ffill, UI_COLOR_IDLE_FG, 0);
    lv_obj_set_style_bg_opa(ffill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(ffill, LV_RADIUS_CIRCLE, 0);
    lv_obj_align(ffill, LV_ALIGN_LEFT_MID, 0, 0);
    s_amb.focus_fill = ffill;

    lv_obj_t *flbl = lv_label_create(box);
    if (flbl == NULL) return ESP_ERR_NO_MEM;
    lv_label_set_text(flbl, "");
    lv_obj_set_style_text_font(flbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(flbl, UI_COLOR_IDLE_FG, 0);
    lv_obj_set_style_text_opa(flbl, 200, 0);
    lv_obj_align(flbl, LV_ALIGN_TOP_MID, 0, 22);
    lv_obj_add_flag(flbl, LV_OBJ_FLAG_HIDDEN);
    s_amb.focus_lbl = flbl;

    /* Clock */
    lv_obj_t *clbl = lv_label_create(box);
    if (clbl == NULL) return ESP_ERR_NO_MEM;
    lv_label_set_text(clbl, "");
    lv_obj_set_style_text_font(clbl, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(clbl, lv_color_hex(0x8C929C), 0);
    lv_obj_align(clbl, LV_ALIGN_BOTTOM_MID, 0, -28);
    lv_obj_add_flag(clbl, LV_OBJ_FLAG_HIDDEN);
    s_amb.clock_lbl = clbl;

    /* Weather + Todo */
    lv_obj_t *wlbl = lv_label_create(box);
    if (wlbl == NULL) return ESP_ERR_NO_MEM;
    lv_label_set_text(wlbl, "");
    lv_obj_set_style_text_font(wlbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(wlbl, lv_color_hex(0x8C929C), 0);
    lv_obj_align(wlbl, LV_ALIGN_BOTTOM_LEFT, 24, -12);
    lv_obj_add_flag(wlbl, LV_OBJ_FLAG_HIDDEN);
    s_amb.weather_lbl = wlbl;

    lv_obj_t *tlbl = lv_label_create(box);
    if (tlbl == NULL) return ESP_ERR_NO_MEM;
    lv_label_set_text(tlbl, "");
    lv_obj_set_style_text_font(tlbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(tlbl, lv_color_hex(0x8C929C), 0);
    lv_obj_align(tlbl, LV_ALIGN_BOTTOM_RIGHT, -24, -12);
    lv_obj_add_flag(tlbl, LV_OBJ_FLAG_HIDDEN);
    s_amb.todo_lbl = tlbl;

    /* Pure-line weather streaks */
    for (int i = 0; i < AMBIENT_RAIN_CNT; i++) {
        lv_obj_t *ln = lv_line_create(canvas);
        if (ln == NULL) return ESP_ERR_NO_MEM;
        lv_obj_set_style_line_width(ln, 2, 0);
        lv_obj_set_style_line_opa(ln, 110, 0);
        lv_obj_set_style_line_rounded(ln, true, 0);
        lv_obj_add_flag(ln, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(ln, LV_OBJ_FLAG_CLICKABLE);
        s_amb.rain[i] = ln;
        s_amb.rain_x[i] = (float)(100 + i * 180);
        s_amb.rain_y[i] = (float)(i * 110);
        s_amb.rain_speed[i] = 4.5f + (float)i * 1.1f;
    }

    s_amb.focus_hidden = true;
    s_amb.clock_hidden = true;
    s_amb.dash_hidden = true;
    s_amb.rain_hidden = true;
    s_amb.muted_color = lv_color_hex(0x8C929C);
    return ESP_OK;
}

void idle_face_ambient_on_show(void)
{
    s_amb.last_poll_ms = 0;
    s_amb.cached_todo_ver = 0xFFFFFFFFu;

    /* Morning wake-up perk once per day between 06:30 and 09:30 */
    if (sys_time_synced()) {
        time_t t = sys_time_ts();
        struct tm tm_now = { 0 };
        localtime_r(&t, &tm_now);
        const int mins = tm_now.tm_hour * 60 + tm_now.tm_min;
        if (mins >= 6 * 60 + 30 && mins <= 9 * 60 + 30 &&
            s_amb.last_morning_yday != tm_now.tm_yday) {
            s_amb.last_morning_yday = tm_now.tm_yday;
            idle_face_wake_nudge();
        }
    }
}

void idle_face_ambient_on_hide(void)
{
    /* Nothing blocking to release. */
}

void idle_face_ambient_mark_dirty(void)
{
    s_amb.last_poll_ms = 0;
}

void idle_face_ambient_tick(uint32_t now_ms, lv_color_t fg_color)
{
    if (s_amb.info_box == NULL) {
        return;
    }

    if (s_amb.last_poll_ms == 0 || (now_ms - s_amb.last_poll_ms) >= AMBIENT_REFRESH_MS) {
        s_amb.last_poll_ms = now_ms;
        refresh_1hz_data(now_ms, fg_color);
    }

    tick_weather_lines(now_ms, fg_color);

    const idle_face_cfg_t *cfg = idle_face_cfg();
    const bool clock_visible = (cfg->info_mode >= IDLE_INFO_CLOCK) && !cfg->hide_time;
    const bool dash_visible = (cfg->info_mode == IDLE_INFO_DASHBOARD);
    const bool need_shift = clock_visible ||
                            dash_visible ||
                            s_amb.focus_active ||
                            idle_face_voice_is_active();
    const float target_y = need_shift ? -32.0f : 0.0f;
    s_amb.y_offset_cur += (target_y - s_amb.y_offset_cur) * 0.14f;
}

int32_t idle_face_ambient_y_offset(void)
{
    return (int32_t)s_amb.y_offset_cur;
}

bool idle_face_ambient_focus_active(void)
{
    return s_amb.focus_active;
}

bool idle_face_ambient_focus_break(void)
{
    return s_amb.focus_break;
}

int idle_face_ambient_weather_code(void)
{
    return s_amb.weather_code;
}

void idle_face_ambient_todo_flags(bool *all_done_today, bool *has_overdue)
{
    if (all_done_today) *all_done_today = s_amb.todo_all_done;
    if (has_overdue) *has_overdue = s_amb.todo_has_overdue;
}

float idle_face_ambient_drowsy_bias(void)
{
    return s_amb.drowsy_bias;
}

bool idle_face_ambient_is_active_anim(void)
{
    return !s_amb.rain_hidden;
}
