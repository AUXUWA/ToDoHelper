/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file page_home.c
 * @brief Full-screen zero-scroll Bento-box home dashboard (800x480 dark gallery).
 *
 * Layout inside the 772x412 inner canvas (800x480 - 44 status bar - 14/12 pad):
 *   Row 1 (236 px):
 *     - Left column (312 px): Hero Clock card (148 px) + Weather card (76 px)
 *     - Right column (448 px): Today Todo Bento card (236 px, up to 3 items)
 *   Row 2 (164 px):
 *     - Four Bento feature cards (152 px each): AI Chat / Words / Calendar / Site
 *     - Right utility stack (116 px): WiFi (76 px) + Settings (76 px)
 *
 * Every dynamic label/colour/visibility is dirty-checked and gated by a cheap
 * fingerprint so 1 Hz ticks repaint zero pixels while idle (AGENT.md 9.0.1.1).
 */

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "pages_internal.h"

#include "ai_service.h"
#include "focus_service.h"
#include "schedule_service.h"
#include "site_service.h"
#include "todo_manager.h"
#include "word_service.h"

static const char *TAG = "page_home";

/* Exact Bento grid geometry (inner canvas: 772 x 412 px, gap = 12 px). */
#define BENTO_GAP               12
#define BENTO_TOP_H             236
#define BENTO_BOT_H             164
#define BENTO_LEFT_W            312
#define BENTO_CLOCK_H           148
#define BENTO_WEATHER_H         76
#define BENTO_TODAY_W           448
#define BENTO_FEAT_W            152
#define BENTO_UTIL_W            116
#define BENTO_UTIL_CARD_H       76

#define HOME_TODAY_MAX_ITEMS    3
#define HOME_AI_POLL_TICKS      5
#define HOME_WORD_TIME_BUCKET   300

/* ------------------------------------------------------------------------- */
/* Widget handles                                                            */
/* ------------------------------------------------------------------------- */

/* Hero clock & weather (left column) */
static lv_obj_t *s_greeting_label;
static lv_obj_t *s_clock_label;
static lv_obj_t *s_date_label;
static lv_obj_t *s_weather_temp_label;
static lv_obj_t *s_weather_main_label;
static lv_obj_t *s_weather_sub_label;

/* Today todo card (right column) */
static lv_obj_t *s_today_card;
static lv_obj_t *s_today_badge_label;
static lv_obj_t *s_today_bar;
static lv_obj_t *s_today_item_row[HOME_TODAY_MAX_ITEMS];
static lv_obj_t *s_today_item_chk[HOME_TODAY_MAX_ITEMS];
static lv_obj_t *s_today_item_label[HOME_TODAY_MAX_ITEMS];
static uint32_t s_today_item_id[HOME_TODAY_MAX_ITEMS];
static lv_obj_t *s_today_hint_label;
static lv_obj_t *s_today_footer_label;

/* Feature Bento cards (bottom left 3) */
typedef struct {
    lv_obj_t *card;
    lv_obj_t *dot;
    lv_obj_t *main;
    lv_obj_t *sub;
} home_bento_card_t;

static home_bento_card_t s_ai_card;
static home_bento_card_t s_word_card;
static home_bento_card_t s_cal_card;
static home_bento_card_t s_site_card;

/* Utility WiFi live indicator */
static lv_obj_t *s_wifi_tile_icon;
static lv_obj_t *s_wifi_tile_dot;

/* ------------------------------------------------------------------------- */
/* Dirty-checking state                                                      */
/* ------------------------------------------------------------------------- */

static uint32_t s_refresh_count;
static bool s_cards_dirty = true;
static uint32_t s_ai_data_tick;

/* Today card fingerprint */
static uint32_t s_today_version;
static int s_today_day = -1;
static bool s_today_synced;
static int s_today_storage = -1;
static long s_today_total_cache = -1;
static long s_today_pending_cache = -1;
static bool s_today_rendered;
static int32_t s_today_bar_max = -1;
static int32_t s_today_bar_value = -1;

/* Word card fingerprint */
typedef struct {
    char book[32];
    size_t total;
    uint32_t daily;
    uint32_t today_rev;
    uint32_t bucket;
    bool valid;
} word_fingerprint_t;

static word_fingerprint_t s_word_fp;

/* Calendar card fingerprint */
static uint32_t s_cal_version;
static uint32_t s_cal_sched_ver;
static int s_cal_day = -1;
static int s_cal_min = -1;
static bool s_cal_synced;
static bool s_cal_valid;

/* Site card fingerprint */
static uint32_t s_site_version;
static bool s_site_rendered;

/* Clock / weather / WiFi early-exit gate */
static bool s_gate_valid;
static uint32_t s_gate_version;
static long s_gate_total = -1;
static long s_gate_pending = -1;
static int s_gate_storage = -1;
static bool s_gate_synced;
static long s_gate_clock = -1;
static int s_gate_day = -1;
static int s_gate_wifi_state = -1;
static bool s_gate_weather_valid;
static int s_gate_weather_temp_x10 = -9999;
static int s_gate_weather_hum = -1;
static char s_gate_weather_city[32];
static char s_gate_weather_cond[32];

/*
 * Greeting line / live focus badge fingerprint.
 *
 * The badge overwrites the greeting, and only its minute field / state / phase
 * is visible, so it must not be redrawn on the 1 Hz tick of the focus timer.
 * Keeping this separate from s_gate_* is what lets home_refresh() stop treating
 * "focus is running" as "the whole dashboard is dirty" (R06).
 */
typedef struct {
    bool valid;
    bool synced;
    int hour;                /* local hour, or -1 when the clock is not synced */
    bool focus_active;
    focus_state_t state;
    focus_phase_t phase;
    uint32_t rem_min;
} greeting_fingerprint_t;

static greeting_fingerprint_t s_greet_fp;

/* ------------------------------------------------------------------------- */
/* Cached LVGL setters                                                       */
/* ------------------------------------------------------------------------- */

static void label_set_text_cached(lv_obj_t *label, const char *text)
{
    if (label == NULL) {
        return;
    }
    if (text == NULL) {
        text = "";
    }
    if (strcmp(lv_label_get_text(label), text) == 0) {
        return;
    }
    lv_label_set_text(label, text);
}

static void obj_set_visible_cached(lv_obj_t *obj, bool visible)
{
    if (obj == NULL) {
        return;
    }
    const bool hidden = lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN);
    if (hidden == !visible) {
        return;
    }
    if (visible) {
        lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

static void label_set_color_cached(lv_obj_t *label, lv_color_t color)
{
    if (label == NULL) {
        return;
    }
    if (lv_color_eq(lv_obj_get_style_text_color(label, LV_PART_MAIN), color)) {
        return;
    }
    lv_obj_set_style_text_color(label, color, 0);
}

static void bg_set_color_cached(lv_obj_t *obj, lv_color_t color)
{
    if (obj == NULL) {
        return;
    }
    if (lv_color_eq(lv_obj_get_style_bg_color(obj, LV_PART_MAIN), color)) {
        return;
    }
    lv_obj_set_style_bg_color(obj, color, 0);
}

/* ------------------------------------------------------------------------- */
/* Shared due-today snapshot (single copy per refresh)                       */
/* ------------------------------------------------------------------------- */

typedef struct {
    bool due_loaded;
    esp_err_t due_err;
    todo_item_t *due_items;
    size_t due_item_count;
    size_t due_count;
} home_todo_snap_t;

static void home_snap_ensure_due(home_todo_snap_t *snap)
{
    if (snap == NULL || snap->due_loaded) {
        return;
    }
    snap->due_loaded = true;
    snap->due_count = todo_count_due_today();
    snap->due_err = todo_list_filtered(TODO_FILTER_DUE_TODAY, &snap->due_items,
                                       &snap->due_item_count);
    if (snap->due_err != ESP_OK) {
        snap->due_items = NULL;
        snap->due_item_count = 0;
    }
}

static void home_snap_release(home_todo_snap_t *snap)
{
    if (snap == NULL) {
        return;
    }
    if (snap->due_items != NULL) {
        todo_free_list(snap->due_items);
    }
    snap->due_items = NULL;
    snap->due_item_count = 0;
}

static bool today_count_done(size_t *out_done)
{
    *out_done = 0;

    todo_item_t *items = NULL;
    size_t count = 0;
    const esp_err_t err = todo_list_filtered(TODO_FILTER_DONE, &items, &count);
    if (err != ESP_OK) {
        SYS_LOGW(TAG, "done list unavailable, today card shows count only");
        return false;
    }
    if (items == NULL) {
        return count == 0;
    }

    for (size_t i = 0; i < count; i++) {
        if (todo_due_bucket(items[i].due_ts) == TODO_DUE_TODAY) {
            (*out_done)++;
        }
    }
    todo_free_list(items);
    return true;
}

/* ------------------------------------------------------------------------- */
/* Renderers                                                                 */
/* ------------------------------------------------------------------------- */

static void today_set_bar(bool visible, int32_t max, int32_t value)
{
    obj_set_visible_cached(s_today_bar, visible);
    if (!visible) {
        s_today_bar_max = -1;
        s_today_bar_value = -1;
        return;
    }
    if (max != s_today_bar_max) {
        s_today_bar_max = max;
        lv_bar_set_range(s_today_bar, 0, max);
    }
    if (value != s_today_bar_value) {
        s_today_bar_value = value;
        lv_bar_set_value(s_today_bar, value, LV_ANIM_OFF);
    }
}

static void today_set_item(int index, const char *text)
{
    if (index < 0 || index >= HOME_TODAY_MAX_ITEMS) {
        return;
    }
    if (text == NULL) {
        obj_set_visible_cached(s_today_item_row[index], false);
        return;
    }
    label_set_text_cached(s_today_item_label[index], text);
    obj_set_visible_cached(s_today_item_row[index], true);
}

static void today_render(const sys_status_t *st, home_todo_snap_t *snap)
{
    if (s_today_card == NULL) {
        return;
    }

    bool synced = sys_time_synced() && st->now_ts > 0;
    int day = -1;
    if (synced) {
        const time_t now = (time_t)st->now_ts;
        struct tm tm_local;
        if (localtime_r(&now, &tm_local) != NULL) {
            day = (tm_local.tm_year + 1900) * 400 + tm_local.tm_yday;
        } else {
            synced = false;
        }
    }

    const int storage = st->sd_available ? 2 : (st->storage_available ? 1 : 0);
    const uint32_t version = todo_version();

    if (s_today_rendered && version == s_today_version && day == s_today_day &&
        synced == s_today_synced && storage == s_today_storage &&
        st->todo_total == s_today_total_cache && st->todo_pending == s_today_pending_cache) {
        return;
    }
    s_today_rendered = true;
    s_today_version = version;
    s_today_day = day;
    s_today_synced = synced;
    s_today_storage = storage;
    s_today_total_cache = st->todo_total;
    s_today_pending_cache = st->todo_pending;

    char buf[96];

    if (!synced) {
        label_set_text_cached(s_today_badge_label, "未校时");
        label_set_color_cached(s_today_badge_label, UI_COLOR_WARNING);
        today_set_bar(false, 0, 0);
        for (int i = 0; i < HOME_TODAY_MAX_ITEMS; i++) {
            today_set_item(i, NULL);
        }
        label_set_text_cached(s_today_hint_label, "校时之后才能按日期筛选今日待办");
        obj_set_visible_cached(s_today_hint_label, true);
        snprintf(buf, sizeof(buf), "共 %ld 项待办 · 待同步 %ld",
                 (long)st->todo_total, (long)st->todo_pending);
        label_set_text_cached(s_today_footer_label, buf);
        return;
    }

    home_snap_ensure_due(snap);
    const size_t count = snap->due_count;
    todo_item_t *items = (snap->due_err == ESP_OK) ? snap->due_items : NULL;
    const size_t item_count = (snap->due_err == ESP_OK) ? snap->due_item_count : 0;

    size_t done_today = 0;
    const bool have_progress = (count > 0) && today_count_done(&done_today);
    const size_t total_today = count + done_today;

    if (count == 0) {
        size_t done_empty = 0;
        if (today_count_done(&done_empty) && done_empty > 0) {
            snprintf(buf, sizeof(buf), "%u / %u", (unsigned)done_empty, (unsigned)done_empty);
            label_set_text_cached(s_today_badge_label, buf);
            label_set_color_cached(s_today_badge_label, UI_COLOR_SUCCESS);
            today_set_bar(true, (int32_t)done_empty, (int32_t)done_empty);
            label_set_text_cached(s_today_hint_label, "今天的待办已全部完成，辛苦啦");
        } else {
            label_set_text_cached(s_today_badge_label, "0 项");
            label_set_color_cached(s_today_badge_label, UI_COLOR_TEXT_SUB);
            today_set_bar(false, 0, 0);
            label_set_text_cached(s_today_hint_label, "今天没有到期的待办，安心专注当下");
        }
        obj_set_visible_cached(s_today_hint_label, true);
    } else {
        if (have_progress && total_today > 0) {
            snprintf(buf, sizeof(buf), "%u / %u", (unsigned)done_today, (unsigned)total_today);
        } else {
            snprintf(buf, sizeof(buf), "%u 项", (unsigned)count);
        }
        label_set_text_cached(s_today_badge_label, buf);
        label_set_color_cached(s_today_badge_label, UI_COLOR_TEXT);
        today_set_bar(have_progress && total_today > 0, (int32_t)total_today,
                      (int32_t)done_today);
        obj_set_visible_cached(s_today_hint_label, false);
    }

    for (int i = 0; i < HOME_TODAY_MAX_ITEMS; i++) {
        const size_t idx = (size_t)i;
        if (items != NULL && idx < item_count) {
            s_today_item_id[i] = items[idx].id;
            today_set_item(i, items[idx].title);
        } else {
            s_today_item_id[i] = 0;
            today_set_item(i, NULL);
        }
    }

    if (count > (size_t)HOME_TODAY_MAX_ITEMS) {
        snprintf(buf, sizeof(buf), "还有 %u 项 · 共 %ld 项待办",
                 (unsigned)(count - HOME_TODAY_MAX_ITEMS), (long)st->todo_total);
    } else if (st->todo_pending > 0) {
        snprintf(buf, sizeof(buf), "共 %ld 项待办 · 待同步 %ld",
                 (long)st->todo_total, (long)st->todo_pending);
    } else {
        snprintf(buf, sizeof(buf), "共 %ld 项待办", (long)st->todo_total);
    }
    label_set_text_cached(s_today_footer_label, buf);
}

static void ai_card_render(bool force)
{
    if (!force && (s_refresh_count - s_ai_data_tick) < HOME_AI_POLL_TICKS) {
        return;
    }
    s_ai_data_tick = s_refresh_count;

    const bool has_key = ai_service_has_api_key();
    const char *model = ai_service_get_model();

    char main_text[32];
    char sub_text[64];
    if (has_key) {
        snprintf(main_text, sizeof(main_text), "已就绪");
        snprintf(sub_text, sizeof(sub_text), "%s",
                 (model != NULL && model[0] != '\0') ? model : AI_DEFAULT_MODEL);
    } else {
        snprintf(main_text, sizeof(main_text), "未配置 Key");
        snprintf(sub_text, sizeof(sub_text), "网页端设置 API Key");
    }

    bg_set_color_cached(s_ai_card.dot, has_key ? UI_COLOR_SUCCESS : UI_COLOR_WARNING);
    label_set_text_cached(s_ai_card.main, main_text);
    label_set_color_cached(s_ai_card.main, has_key ? UI_COLOR_TEXT : UI_COLOR_WARNING);
    label_set_text_cached(s_ai_card.sub, sub_text);
}

static void word_card_render(bool force)
{
    const char *book = word_get_book();
    char book_name[sizeof(s_word_fp.book)];
    snprintf(book_name, sizeof(book_name), "%s",
             (book != NULL && book[0] != '\0') ? book : "未选词书");
    const size_t total = word_count();
    const uint32_t daily = word_get_daily_count();
    const uint32_t today_rev = word_get_today_reviewed();
    const uint32_t bucket = s_refresh_count / HOME_WORD_TIME_BUCKET;

    if (!force && s_word_fp.valid &&
        s_word_fp.total == total && s_word_fp.daily == daily &&
        s_word_fp.today_rev == today_rev &&
        s_word_fp.bucket == bucket && strcmp(s_word_fp.book, book_name) == 0) {
        return;
    }

    snprintf(s_word_fp.book, sizeof(s_word_fp.book), "%s", book_name);
    s_word_fp.total = total;
    s_word_fp.daily = daily;
    s_word_fp.today_rev = today_rev;
    s_word_fp.bucket = bucket;
    s_word_fp.valid = true;

    word_stats_t stats;
    const bool have_stats = (word_stats(&stats) == ESP_OK);

    char main_text[40];
    char sub_text[72];
    if (have_stats) {
        if (stats.due > 0) {
            snprintf(main_text, sizeof(main_text), "待复习 %u 词", (unsigned)stats.due);
        } else if (today_rev > 0) {
            snprintf(main_text, sizeof(main_text), "今日已学 %u 词", (unsigned)today_rev);
        } else {
            snprintf(main_text, sizeof(main_text), "共 %u 词", (unsigned)stats.total);
        }
    } else {
        snprintf(main_text, sizeof(main_text), "词库载入中");
    }
    const uint32_t streak = word_get_streak_days();
    if (streak > 0) {
        snprintf(sub_text, sizeof(sub_text), "%s · 连击 %u 天", book_name, (unsigned)streak);
    } else {
        snprintf(sub_text, sizeof(sub_text), "%s · 生词本 %u", book_name, (unsigned)word_notebook_count());
    }

    label_set_text_cached(s_word_card.main, main_text);
    label_set_color_cached(s_word_card.main,
                           (have_stats && stats.due == 0 && today_rev > 0) ? UI_COLOR_SUCCESS : UI_COLOR_TEXT);
    label_set_text_cached(s_word_card.sub, sub_text);
}

static esp_err_t word_event_cb(int32_t event_id, void *data)
{
    (void)event_id;
    (void)data;
    s_cards_dirty = true;
    return ESP_OK;
}

static void cal_card_render(const sys_status_t *st, bool force, home_todo_snap_t *snap)
{
    bool synced = sys_time_synced() && st->now_ts > 0;
    int day = -1;
    int now_min = -1;
    char main_text[32] = "";

    if (synced) {
        const time_t now = (time_t)st->now_ts;
        struct tm tm_local;
        if (localtime_r(&now, &tm_local) != NULL) {
            day = (tm_local.tm_year + 1900) * 400 + tm_local.tm_yday;
            now_min = tm_local.tm_hour * 60 + tm_local.tm_min;
            snprintf(main_text, sizeof(main_text), "%d 月 %d 日",
                     tm_local.tm_mon + 1, tm_local.tm_mday);
        } else {
            synced = false;
        }
    }

    const uint32_t version = todo_version();
    const uint32_t sched_ver = schedule_version();
    if (!force && s_cal_valid && version == s_cal_version &&
        sched_ver == s_cal_sched_ver && day == s_cal_day &&
        now_min == s_cal_min && synced == s_cal_synced) {
        return;
    }
    s_cal_valid = true;
    s_cal_version = version;
    s_cal_sched_ver = sched_ver;
    s_cal_day = day;
    s_cal_min = now_min;
    s_cal_synced = synced;

    if (!synced) {
        label_set_text_cached(s_cal_card.main, "未同步");
        label_set_color_cached(s_cal_card.main, UI_COLOR_WARNING);
        label_set_text_cached(s_cal_card.sub, "校时后显示日程");
        return;
    }

    label_set_text_cached(s_cal_card.main, main_text);
    label_set_color_cached(s_cal_card.main, UI_COLOR_TEXT);

    schedule_today_summary_t ss;
    char sub_text[80];
    if (schedule_get_today_summary(&ss) == ESP_OK && ss.current_week > 0 && ss.today_count > 0) {
        if (ss.has_current) {
            snprintf(sub_text, sizeof(sub_text), "上课中 · %s", ss.current_name);
        } else if (ss.has_next) {
            snprintf(sub_text, sizeof(sub_text), "今日 %u 节 · %02u:%02u %s",
                     (unsigned)ss.today_count,
                     (unsigned)(ss.next_start_min / 60u),
                     (unsigned)(ss.next_start_min % 60u),
                     ss.next_name);
        } else {
            snprintf(sub_text, sizeof(sub_text), "今日 %u 节课已结束",
                     (unsigned)ss.today_count);
        }
        label_set_text_cached(s_cal_card.sub, sub_text);
        return;
    }

    home_snap_ensure_due(snap);
    if (snap->due_err != ESP_OK) {
        snprintf(sub_text, sizeof(sub_text), "日程暂不可用");
    } else if (snap->due_item_count == 0) {
        snprintf(sub_text, sizeof(sub_text), "今天没有到期");
    } else {
        snprintf(sub_text, sizeof(sub_text), "今天 %u 项到期", (unsigned)snap->due_item_count);
    }
    label_set_text_cached(s_cal_card.sub, sub_text);
}

static void site_card_render(bool force)
{
    const uint32_t version = site_data_version();
    if (!force && s_site_rendered && version == s_site_version) {
        return;
    }
    s_site_rendered = true;
    s_site_version = version;

    site_summary_t sum;
    (void)site_get_summary(&sum);

    const bool has_any = sum.gh_valid || sum.blog_valid;
    bg_set_color_cached(s_site_card.dot, has_any ? UI_COLOR_SUCCESS : UI_COLOR_TEXT_MUTED);

    char main_text[40];
    char sub_text[96];

    if (sum.gh_valid) {
        snprintf(main_text, sizeof(main_text), "%lu 提交", (unsigned long)sum.gh_total);
    } else {
        snprintf(main_text, sizeof(main_text), "博客 · GitHub");
    }

    if (sum.gh_valid && sum.blog_valid) {
        if (sum.gh_streak_current > 0) {
            snprintf(sub_text, sizeof(sub_text), "连更 %u 天 · %u 篇博客",
                     (unsigned)sum.gh_streak_current, (unsigned)sum.blog_total);
        } else {
            snprintf(sub_text, sizeof(sub_text), "活跃 %u 天 · %u 篇博客",
                     (unsigned)sum.gh_active_days, (unsigned)sum.blog_total);
        }
    } else if (sum.gh_valid) {
        if (sum.gh_streak_current > 0) {
            snprintf(sub_text, sizeof(sub_text), "连更 %u 天 · 今日 %u",
                     (unsigned)sum.gh_streak_current, (unsigned)sum.gh_today);
        } else {
            snprintf(sub_text, sizeof(sub_text), "活跃 %u 天 · 今日 %u",
                     (unsigned)sum.gh_active_days, (unsigned)sum.gh_today);
        }
    } else if (sum.blog_valid && sum.latest_title[0] != '\0') {
        strlcpy(sub_text, sum.latest_title, sizeof(sub_text));
    } else {
        snprintf(sub_text, sizeof(sub_text), "博客与热力图");
    }

    label_set_text_cached(s_site_card.main, main_text);
    label_set_color_cached(s_site_card.main, has_any ? UI_COLOR_TEXT : UI_COLOR_TEXT_SUB);
    label_set_text_cached(s_site_card.sub, sub_text);
}

static esp_err_t site_event_cb(int32_t event_id, void *data)
{
    (void)event_id;
    (void)data;
    s_cards_dirty = true;
    return ESP_OK;
}

/**
 * Greeting line + live focus badge, dirty-checked on its own.
 *
 * Called once per tick (before the dashboard gate), but it only writes when the
 * visible content changes: focus minute / state / phase, the local hour, or the
 * clock sync state. A running focus timer therefore updates one label once a
 * minute instead of forcing a full hero/weather repaint every second.
 */
static void greeting_render(bool synced, const struct tm *tm_ptr)
{
    if (s_greeting_label == NULL) {
        return;
    }

    focus_snapshot_t fsnap;
    const bool focus_active = (focus_get_snapshot(&fsnap) == ESP_OK &&
                               fsnap.state != FOCUS_STATE_IDLE);
    const int hour = (synced && tm_ptr != NULL) ? tm_ptr->tm_hour : -1;
    /* Minute granularity on purpose: the badge is only rewritten when this
     * value changes, so it must not print a seconds field (R06). */
    const uint32_t rem_min = focus_active ? (fsnap.remaining_sec / 60u) : 0;
    const focus_state_t state = focus_active ? fsnap.state : FOCUS_STATE_IDLE;
    const focus_phase_t phase = focus_active ? fsnap.phase : FOCUS_PHASE_WORK;

    if (s_greet_fp.valid && s_greet_fp.synced == synced && s_greet_fp.hour == hour &&
        s_greet_fp.focus_active == focus_active && s_greet_fp.state == state &&
        s_greet_fp.phase == phase && s_greet_fp.rem_min == rem_min) {
        return;
    }
    s_greet_fp.valid = true;
    s_greet_fp.synced = synced;
    s_greet_fp.hour = hour;
    s_greet_fp.focus_active = focus_active;
    s_greet_fp.state = state;
    s_greet_fp.phase = phase;
    s_greet_fp.rem_min = rem_min;

    if (focus_active) {
        char fbuf[48];
        const char *ftag = (state == FOCUS_STATE_PAUSED) ? "专注暂停"
                           : (phase == FOCUS_PHASE_BREAK ? "短休息" : "专注中");
        snprintf(fbuf, sizeof(fbuf), "%s · %u 分钟", ftag, (unsigned)rem_min);
        label_set_text_cached(s_greeting_label, fbuf);
        label_set_color_cached(s_greeting_label,
                               (phase == FOCUS_PHASE_BREAK) ? UI_COLOR_SUCCESS : UI_COLOR_ACCENT);
        return;
    }

    if (hour < 0) {
        label_set_text_cached(s_greeting_label, "ToDoHelper · 桌面助手");
        label_set_color_cached(s_greeting_label, UI_COLOR_TEXT_MUTED);
        return;
    }

    const char *greet = "你好";
    if (hour >= 5 && hour < 11) {
        greet = "早上好";
    } else if (hour >= 11 && hour < 14) {
        greet = "中午好";
    } else if (hour >= 14 && hour < 18) {
        greet = "下午好";
    } else if (hour >= 18 && hour < 23) {
        greet = "晚上好";
    } else {
        greet = "夜深了";
    }
    label_set_text_cached(s_greeting_label, greet);
    label_set_color_cached(s_greeting_label, UI_COLOR_TEXT_MUTED);
}

static void hero_and_weather_render(const sys_status_t *st, bool synced, const struct tm *tm_ptr)
{
    /* Clock + date. The greeting line is owned by greeting_render(). */
    if (!synced || tm_ptr == NULL) {
        label_set_text_cached(s_clock_label, "--:--");
        label_set_color_cached(s_clock_label, UI_COLOR_TEXT_MUTED);
        label_set_text_cached(s_date_label, "等待网络校时");
    } else {
        char clk[16];
        snprintf(clk, sizeof(clk), "%02d:%02d", tm_ptr->tm_hour, tm_ptr->tm_min);
        label_set_text_cached(s_clock_label, clk);
        label_set_color_cached(s_clock_label, UI_COLOR_TEXT);

        static const char *const weekdays[] = { "日", "一", "二", "三", "四", "五", "六" };
        const char *wd = (tm_ptr->tm_wday >= 0 && tm_ptr->tm_wday < 7)
                             ? weekdays[tm_ptr->tm_wday]
                             : "?";
        char dstr[64];
        snprintf(dstr, sizeof(dstr), "%04d 年 %02d 月 %02d 日 · 星期%s",
                 tm_ptr->tm_year + 1900, tm_ptr->tm_mon + 1, tm_ptr->tm_mday, wd);
        label_set_text_cached(s_date_label, dstr);
    }

    /* Weather Bento card */
    if (st->weather_valid) {
        char tbuf[16];
        snprintf(tbuf, sizeof(tbuf), "%.0f°", (double)st->weather_temp);
        label_set_text_cached(s_weather_temp_label, tbuf);
        label_set_color_cached(s_weather_temp_label, UI_COLOR_TEXT);

        char mbuf[64];
        if (st->weather_condition[0] != '\0') {
            snprintf(mbuf, sizeof(mbuf), "%s · %s", st->weather_city, st->weather_condition);
        } else {
            snprintf(mbuf, sizeof(mbuf), "%s", st->weather_city);
        }
        label_set_text_cached(s_weather_main_label, mbuf);

        char sbuf[32];
        snprintf(sbuf, sizeof(sbuf), "相对湿度 %d%%", st->weather_humidity);
        label_set_text_cached(s_weather_sub_label, sbuf);
    } else {
        label_set_text_cached(s_weather_temp_label, "--°");
        label_set_color_cached(s_weather_temp_label, UI_COLOR_TEXT_MUTED);
        label_set_text_cached(s_weather_main_label, "天气");
        label_set_text_cached(s_weather_sub_label, "联网后自动更新");
    }

    /* WiFi quick tile live dot */
    lv_color_t wcol = UI_COLOR_TEXT_MUTED;
    if (st->wifi_connected) {
        wcol = UI_COLOR_SUCCESS;
    } else if (st->wifi_connecting) {
        wcol = UI_COLOR_WARNING;
    }
    label_set_color_cached(s_wifi_tile_icon, st->wifi_connected ? UI_COLOR_TEXT : UI_COLOR_TEXT_SUB);
    bg_set_color_cached(s_wifi_tile_dot, wcol);
}

static void home_refresh(void)
{
    sys_status_t st;
    if (sys_status_get(&st) != ESP_OK) {
        return;
    }

    const int storage = st.sd_available ? 2 : (st.storage_available ? 1 : 0);
    const uint32_t version = todo_version();
    bool synced = sys_time_synced() && st.now_ts > 0;
    long clock_key = -1;
    int day_key = -1;
    struct tm tm_local;
    bool have_tm = false;

    if (synced) {
        const time_t now = (time_t)st.now_ts;
        if (localtime_r(&now, &tm_local) != NULL) {
            have_tm = true;
            clock_key = (long)(tm_local.tm_year + 1900) * 525960L +
                        (long)tm_local.tm_yday * 1440L + tm_local.tm_hour * 60 + tm_local.tm_min;
            day_key = (tm_local.tm_year + 1900) * 400 + tm_local.tm_yday;
        } else {
            synced = false;
        }
    }

    const int wifi_state = st.wifi_connected ? 2 : (st.wifi_connecting ? 1 : 0);
    const int temp_x10 = st.weather_valid ? (int)lroundf(st.weather_temp * 10.0f) : -9999;

    /*
     * The greeting / focus badge has its own dirty check and is deliberately
     * *not* part of the gate below: while a focus session runs it changes at
     * most once a minute, and it must still be refreshed on every tick so a
     * pause/resume shows up immediately instead of at the next minute boundary.
     */
    greeting_render(synced, have_tm ? &tm_local : NULL);

    s_refresh_count++;
    const bool ai_due = (s_refresh_count - s_ai_data_tick) >= HOME_AI_POLL_TICKS;
    if (s_gate_valid && !s_cards_dirty && !ai_due && version == s_gate_version &&
        st.todo_total == s_gate_total && st.todo_pending == s_gate_pending &&
        storage == s_gate_storage && synced == s_gate_synced &&
        clock_key == s_gate_clock && day_key == s_gate_day &&
        wifi_state == s_gate_wifi_state &&
        st.weather_valid == s_gate_weather_valid &&
        temp_x10 == s_gate_weather_temp_x10 &&
        st.weather_humidity == s_gate_weather_hum &&
        strncmp(st.weather_city, s_gate_weather_city, sizeof(s_gate_weather_city) - 1) == 0 &&
        strncmp(st.weather_condition, s_gate_weather_cond, sizeof(s_gate_weather_cond) - 1) == 0) {
        return;
    }

    s_gate_valid = true;
    s_gate_version = version;
    s_gate_total = st.todo_total;
    s_gate_pending = st.todo_pending;
    s_gate_storage = storage;
    s_gate_synced = synced;
    s_gate_clock = clock_key;
    s_gate_day = day_key;
    s_gate_wifi_state = wifi_state;
    s_gate_weather_valid = st.weather_valid;
    s_gate_weather_temp_x10 = temp_x10;
    s_gate_weather_hum = st.weather_humidity;
    strlcpy(s_gate_weather_city, st.weather_city, sizeof(s_gate_weather_city));
    strlcpy(s_gate_weather_cond, st.weather_condition, sizeof(s_gate_weather_cond));

    hero_and_weather_render(&st, synced, have_tm ? &tm_local : NULL);

    home_todo_snap_t snap = { 0 };
    today_render(&st, &snap);

    const bool force_cards = s_cards_dirty;
    s_cards_dirty = false;
    ai_card_render(force_cards);
    word_card_render(force_cards);
    cal_card_render(&st, force_cards, &snap);
    site_card_render(force_cards);
    home_snap_release(&snap);
}

/* ------------------------------------------------------------------------- */
/* Bento construction helpers                                                */
/* ------------------------------------------------------------------------- */

static void nav_card_clicked_cb(lv_event_t *e)
{
    const ui_page_id_t target = (ui_page_id_t)(intptr_t)lv_event_get_user_data(e);
    if (target >= UI_PAGE_MAX) {
        return;
    }
    (void)ui_nav_push(target);
}

/** Create a dark-gallery Bento card with 1 px hairline border & press feedback. */
static lv_obj_t *bento_card_create(lv_obj_t *parent, int32_t w, int32_t h,
                                   ui_page_id_t target)
{
    lv_obj_t *card = lv_obj_create(parent);
    if (card == NULL) {
        return NULL;
    }
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, w, h);
    lv_obj_set_style_bg_color(card, UI_COLOR_SURFACE, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, UI_COLOR_BORDER, 0);
    lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, UI_CARD_RADIUS, 0);
    lv_obj_set_style_pad_all(card, UI_CARD_PAD, 0);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    if (target < UI_PAGE_MAX) {
        lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(card, UI_COLOR_SURFACE_ALT, LV_STATE_PRESSED);
        lv_obj_set_style_border_color(card, UI_COLOR_BORDER_STRONG, LV_STATE_PRESSED);
        lv_obj_add_event_cb(card, nav_card_clicked_cb, LV_EVENT_CLICKED,
                            (void *)(intptr_t)target);
    }
    return card;
}

static lv_obj_t *make_dot(lv_obj_t *parent, int32_t sz, lv_color_t color)
{
    lv_obj_t *d = lv_obj_create(parent);
    if (d == NULL) {
        return NULL;
    }
    lv_obj_remove_style_all(d);
    lv_obj_set_size(d, sz, sz);
    lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(d, color, 0);
    lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
    lv_obj_remove_flag(d, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(d, LV_OBJ_FLAG_CLICKABLE);
    return d;
}

static lv_obj_t *make_spacer(lv_obj_t *parent)
{
    lv_obj_t *sp = lv_obj_create(parent);
    if (sp == NULL) {
        return NULL;
    }
    lv_obj_remove_style_all(sp);
    lv_obj_set_size(sp, 1, 1);
    lv_obj_set_flex_grow(sp, 1);
    lv_obj_remove_flag(sp, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(sp, LV_OBJ_FLAG_CLICKABLE);
    return sp;
}

static esp_err_t build_left_column(lv_obj_t *parent)
{
    lv_obj_t *col = lv_obj_create(parent);
    if (col == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, BENTO_LEFT_W, BENTO_TOP_H);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(col, BENTO_GAP, 0);
    lv_obj_remove_flag(col, LV_OBJ_FLAG_SCROLLABLE);

    /* ---- Hero Clock Card (312 x 148) -> tap enters Focus Pomodoro ---- */
    lv_obj_t *clk_card = bento_card_create(col, BENTO_LEFT_W, BENTO_CLOCK_H, UI_PAGE_FOCUS);
    if (clk_card == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_set_flex_flow(clk_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(clk_card, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_hor(clk_card, 18, 0);
    lv_obj_set_style_pad_ver(clk_card, 14, 0);

    lv_obj_t *clk_top = lv_obj_create(clk_card);
    if (clk_top == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(clk_top);
    lv_obj_set_width(clk_top, LV_PCT(100));
    lv_obj_set_height(clk_top, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(clk_top, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(clk_top, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(clk_top, 6, 0);
    lv_obj_remove_flag(clk_top, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(clk_top, LV_OBJ_FLAG_CLICKABLE);

    s_greeting_label = lv_label_create(clk_top);
    lv_label_set_text(s_greeting_label, "ToDoHelper · 桌面助手");
    lv_obj_set_flex_grow(s_greeting_label, 1);
    lv_label_set_long_mode(s_greeting_label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(s_greeting_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_greeting_label, UI_COLOR_TEXT_MUTED, 0);

    lv_obj_t *focus_hint = lv_label_create(clk_top);
    lv_label_set_text(focus_hint, "番茄专注 " LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_font(focus_hint, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(focus_hint, UI_COLOR_ACCENT, 0);

    s_clock_label = lv_label_create(clk_card);
    lv_label_set_text(s_clock_label, "--:--");
    lv_obj_set_style_text_font(s_clock_label, ui_font(UI_FONT_HUGE), 0);
    lv_obj_set_style_text_color(s_clock_label, UI_COLOR_TEXT_MUTED, 0);

    s_date_label = lv_label_create(clk_card);
    lv_label_set_text(s_date_label, "等待网络校时");
    lv_obj_set_width(s_date_label, LV_PCT(100));
    lv_label_set_long_mode(s_date_label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(s_date_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_date_label, UI_COLOR_TEXT_SUB, 0);

    /* ---- Live Weather Bento Card (312 x 76) ---- */
    lv_obj_t *w_card = bento_card_create(col, BENTO_LEFT_W, BENTO_WEATHER_H, UI_PAGE_WEATHER);
    if (w_card == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_set_flex_flow(w_card, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(w_card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(w_card, 18, 0);
    lv_obj_set_style_pad_ver(w_card, 10, 0);
    lv_obj_set_style_pad_column(w_card, 14, 0);

    s_weather_temp_label = lv_label_create(w_card);
    lv_label_set_text(s_weather_temp_label, "--°");
    lv_obj_set_style_text_font(s_weather_temp_label, ui_font(UI_FONT_TITLE), 0);
    lv_obj_set_style_text_color(s_weather_temp_label, UI_COLOR_TEXT_MUTED, 0);

    lv_obj_t *w_info = lv_obj_create(w_card);
    if (w_info == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(w_info);
    lv_obj_set_flex_grow(w_info, 1);
    lv_obj_set_height(w_info, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(w_info, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(w_info, 2, 0);
    lv_obj_remove_flag(w_info, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(w_info, LV_OBJ_FLAG_CLICKABLE);

    s_weather_main_label = lv_label_create(w_info);
    lv_label_set_text(s_weather_main_label, "天气");
    lv_obj_set_width(s_weather_main_label, LV_PCT(100));
    lv_label_set_long_mode(s_weather_main_label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(s_weather_main_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_weather_main_label, UI_COLOR_TEXT, 0);

    s_weather_sub_label = lv_label_create(w_info);
    lv_label_set_text(s_weather_sub_label, "联网后自动更新");
    lv_obj_set_width(s_weather_sub_label, LV_PCT(100));
    lv_label_set_long_mode(s_weather_sub_label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(s_weather_sub_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_weather_sub_label, UI_COLOR_TEXT_MUTED, 0);

    lv_obj_t *w_chev = lv_label_create(w_card);
    lv_label_set_text(w_chev, LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_font(w_chev, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(w_chev, UI_COLOR_CHEVRON, 0);

    return ESP_OK;
}

static void home_today_check_cb(lv_event_t *e)
{
    lv_event_stop_bubbling(e);
    const int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < 0 || idx >= HOME_TODAY_MAX_ITEMS) {
        return;
    }
    const uint32_t id = s_today_item_id[idx];
    if (id == 0) {
        return;
    }
    if (todo_set_done(id, true) == ESP_OK) {
        s_cards_dirty = true;
        ui_toast("已完成待办");
        home_refresh();
    }
}

static esp_err_t build_today_card(lv_obj_t *parent)
{
    s_today_card = bento_card_create(parent, BENTO_TODAY_W, BENTO_TOP_H, UI_PAGE_TODO);
    if (s_today_card == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_set_flex_flow(s_today_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_today_card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_hor(s_today_card, 18, 0);
    lv_obj_set_style_pad_ver(s_today_card, 16, 0);
    lv_obj_set_style_pad_row(s_today_card, 10, 0);

    /* Header row: icon + title + counter pill + chevron */
    lv_obj_t *hdr = lv_obj_create(s_today_card);
    if (hdr == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(hdr);
    lv_obj_set_width(hdr, LV_PCT(100));
    lv_obj_set_height(hdr, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(hdr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(hdr, 8, 0);
    lv_obj_remove_flag(hdr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(hdr, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *title = lv_label_create(hdr);
    lv_label_set_text(title, LV_SYMBOL_LIST "  今日待办");
    lv_obj_set_style_text_font(title, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(title, UI_COLOR_TEXT, 0);
    lv_obj_set_flex_grow(title, 1);

    lv_obj_t *badge = lv_obj_create(hdr);
    if (badge == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(badge);
    lv_obj_set_size(badge, LV_SIZE_CONTENT, 24);
    lv_obj_set_style_bg_color(badge, UI_COLOR_PILL_BG, 0);
    lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(badge, 1, 0);
    lv_obj_set_style_border_color(badge, UI_COLOR_BORDER, 0);
    lv_obj_set_style_border_opa(badge, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(badge, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(badge, 10, 0);
    lv_obj_set_flex_flow(badge, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(badge, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(badge, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(badge, LV_OBJ_FLAG_CLICKABLE);

    s_today_badge_label = lv_label_create(badge);
    lv_label_set_text(s_today_badge_label, "0 项");
    lv_obj_set_style_text_font(s_today_badge_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_today_badge_label, UI_COLOR_TEXT_SUB, 0);

    lv_obj_t *chev = lv_label_create(hdr);
    lv_label_set_text(chev, LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_font(chev, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(chev, UI_COLOR_CHEVRON, 0);

    /* Thin modern progress track (4 px) */
    s_today_bar = lv_bar_create(s_today_card);
    if (s_today_bar == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_set_width(s_today_bar, LV_PCT(100));
    lv_obj_set_height(s_today_bar, 4);
    lv_obj_set_style_pad_all(s_today_bar, 0, 0);
    lv_obj_set_style_border_width(s_today_bar, 0, 0);
    lv_obj_set_style_shadow_width(s_today_bar, 0, 0);
    lv_obj_set_style_bg_color(s_today_bar, UI_COLOR_SURFACE_ALT, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_today_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(s_today_bar, 2, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_today_bar, UI_COLOR_SUCCESS, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_today_bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(s_today_bar, 2, LV_PART_INDICATOR);
    lv_obj_remove_flag(s_today_bar, LV_OBJ_FLAG_CLICKABLE);
    obj_set_visible_cached(s_today_bar, false);

    /* Up to 3 clean interactive todo items (tap checkbox to complete directly) */
    for (int i = 0; i < HOME_TODAY_MAX_ITEMS; i++) {
        lv_obj_t *row = lv_obj_create(s_today_card);
        if (row == NULL) {
            return ESP_ERR_NO_MEM;
        }
        lv_obj_remove_style_all(row);
        lv_obj_set_width(row, LV_PCT(100));
        lv_obj_set_height(row, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(row, 10, 0);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE);

        lv_obj_t *chk = lv_button_create(row);
        if (chk == NULL) {
            return ESP_ERR_NO_MEM;
        }
        lv_obj_remove_style_all(chk);
        lv_obj_set_size(chk, 28, 28);
        lv_obj_set_ext_click_area(chk, 12);
        lv_obj_set_style_bg_color(chk, UI_COLOR_SURFACE_ALT, 0);
        lv_obj_set_style_bg_opa(chk, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(chk, 1, 0);
        lv_obj_set_style_border_color(chk, UI_COLOR_BORDER_STRONG, 0);
        lv_obj_set_style_border_opa(chk, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(chk, 7, 0);
        lv_obj_set_style_bg_color(chk, UI_COLOR_PRIMARY, LV_STATE_PRESSED);
        lv_obj_add_event_cb(chk, home_today_check_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        lv_obj_t *lbl = lv_label_create(row);
        if (lbl == NULL) {
            return ESP_ERR_NO_MEM;
        }
        lv_obj_set_flex_grow(lbl, 1);
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_style_text_font(lbl, ui_font(UI_FONT_SMALL), 0);
        lv_obj_set_style_text_color(lbl, UI_COLOR_TEXT, 0);

        obj_set_visible_cached(row, false);
        s_today_item_row[i] = row;
        s_today_item_chk[i] = chk;
        s_today_item_label[i] = lbl;
    }

    s_today_hint_label = lv_label_create(s_today_card);
    if (s_today_hint_label == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_set_width(s_today_hint_label, LV_PCT(100));
    lv_label_set_long_mode(s_today_hint_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(s_today_hint_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_today_hint_label, UI_COLOR_TEXT_MUTED, 0);
    obj_set_visible_cached(s_today_hint_label, false);

    (void)make_spacer(s_today_card);

    /* Footer row */
    lv_obj_t *ftr = lv_obj_create(s_today_card);
    if (ftr == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(ftr);
    lv_obj_set_width(ftr, LV_PCT(100));
    lv_obj_set_height(ftr, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(ftr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(ftr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(ftr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(ftr, LV_OBJ_FLAG_CLICKABLE);

    s_today_footer_label = lv_label_create(ftr);
    lv_label_set_text(s_today_footer_label, "");
    lv_obj_set_style_text_font(s_today_footer_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_today_footer_label, UI_COLOR_TEXT_MUTED, 0);

    lv_obj_t *all_lbl = lv_label_create(ftr);
    lv_label_set_text(all_lbl, "全部清单");
    lv_obj_set_style_text_font(all_lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(all_lbl, UI_COLOR_TEXT_SUB, 0);

    return ESP_OK;
}

static esp_err_t build_feature_card(lv_obj_t *parent, const char *symbol, const char *title,
                                    bool with_dot, lv_color_t accent, ui_page_id_t target,
                                    home_bento_card_t *out)
{
    memset(out, 0, sizeof(*out));

    lv_obj_t *card = bento_card_create(parent, BENTO_FEAT_W, BENTO_BOT_H, target);
    if (card == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_hor(card, 14, 0);
    lv_obj_set_style_pad_ver(card, 14, 0);
    lv_obj_set_style_pad_row(card, 4, 0);
    out->card = card;

    /* Top eyebrow: dot/symbol + title + chevron */
    lv_obj_t *top = lv_obj_create(card);
    if (top == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(top);
    lv_obj_set_width(top, LV_PCT(100));
    lv_obj_set_height(top, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(top, 6, 0);
    lv_obj_remove_flag(top, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(top, LV_OBJ_FLAG_CLICKABLE);

    if (with_dot) {
        out->dot = make_dot(top, 7, accent);
    } else if (symbol != NULL) {
        lv_obj_t *sym = lv_label_create(top);
        lv_label_set_text(sym, symbol);
        lv_obj_set_style_text_font(sym, ui_font(UI_FONT_SMALL), 0);
        lv_obj_set_style_text_color(sym, accent, 0);
    }

    lv_obj_t *ttl = lv_label_create(top);
    lv_label_set_text(ttl, title);
    lv_label_set_long_mode(ttl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(ttl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(ttl, UI_COLOR_TEXT_SUB, 0);
    lv_obj_set_flex_grow(ttl, 1);

    lv_obj_t *chev = lv_label_create(top);
    lv_label_set_text(chev, LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_font(chev, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(chev, UI_COLOR_CHEVRON, 0);

    (void)make_spacer(card);

    out->main = lv_label_create(card);
    if (out->main == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_set_width(out->main, LV_PCT(100));
    lv_label_set_long_mode(out->main, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(out->main, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(out->main, UI_COLOR_TEXT, 0);
    lv_label_set_text(out->main, "");

    out->sub = lv_label_create(card);
    if (out->sub == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_set_width(out->sub, LV_PCT(100));
    lv_label_set_long_mode(out->sub, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(out->sub, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(out->sub, UI_COLOR_TEXT_MUTED, 0);
    lv_label_set_text(out->sub, "");

    return ESP_OK;
}

static esp_err_t build_utility_column(lv_obj_t *parent)
{
    lv_obj_t *col = lv_obj_create(parent);
    if (col == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, BENTO_UTIL_W, BENTO_BOT_H);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, BENTO_GAP, 0);
    lv_obj_remove_flag(col, LV_OBJ_FLAG_SCROLLABLE);

    /* ---- WiFi compact Bento (124 x 76) ---- */
    lv_obj_t *wifi_card = bento_card_create(col, BENTO_UTIL_W, BENTO_UTIL_CARD_H, UI_PAGE_WIFI);
    if (wifi_card == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_set_flex_flow(wifi_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(wifi_card, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_hor(wifi_card, 14, 0);
    lv_obj_set_style_pad_ver(wifi_card, 10, 0);

    lv_obj_t *w_top = lv_obj_create(wifi_card);
    lv_obj_remove_style_all(w_top);
    lv_obj_set_width(w_top, LV_PCT(100));
    lv_obj_set_height(w_top, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(w_top, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(w_top, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(w_top, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(w_top, LV_OBJ_FLAG_CLICKABLE);

    s_wifi_tile_icon = lv_label_create(w_top);
    lv_label_set_text(s_wifi_tile_icon, LV_SYMBOL_WIFI);
    lv_obj_set_style_text_font(s_wifi_tile_icon, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_wifi_tile_icon, UI_COLOR_TEXT_SUB, 0);

    s_wifi_tile_dot = make_dot(w_top, 6, UI_COLOR_TEXT_MUTED);

    lv_obj_t *w_lbl = lv_label_create(wifi_card);
    lv_label_set_text(w_lbl, "WiFi");
    lv_obj_set_style_text_font(w_lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(w_lbl, UI_COLOR_TEXT, 0);

    /* ---- Settings compact Bento (124 x 76) ---- */
    lv_obj_t *set_card = bento_card_create(col, BENTO_UTIL_W, BENTO_UTIL_CARD_H, UI_PAGE_SETTINGS);
    if (set_card == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_set_flex_flow(set_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(set_card, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_hor(set_card, 14, 0);
    lv_obj_set_style_pad_ver(set_card, 10, 0);

    lv_obj_t *s_top = lv_obj_create(set_card);
    lv_obj_remove_style_all(s_top);
    lv_obj_set_width(s_top, LV_PCT(100));
    lv_obj_set_height(s_top, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_top, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_top, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(s_top, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(s_top, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *s_ico = lv_label_create(s_top);
    lv_label_set_text(s_ico, LV_SYMBOL_SETTINGS);
    lv_obj_set_style_text_font(s_ico, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_ico, UI_COLOR_TEXT_SUB, 0);

    lv_obj_t *s_chev = lv_label_create(s_top);
    lv_label_set_text(s_chev, LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_font(s_chev, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_chev, UI_COLOR_CHEVRON, 0);

    lv_obj_t *s_lbl = lv_label_create(set_card);
    lv_label_set_text(s_lbl, "设置");
    lv_obj_set_style_text_font(s_lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_lbl, UI_COLOR_TEXT, 0);

    return ESP_OK;
}

static esp_err_t home_create(lv_obj_t *parent)
{
    /* Fresh labels: force the greeting/badge dirty check to render once even if
     * the page container is built again (page cache eviction / rebuild). */
    s_greet_fp.valid = false;

    /* Exact zero-scroll 800x436 Bento canvas (pad 14 hor / 12 ver -> 772x412). */
    lv_obj_set_style_pad_hor(parent, UI_PAGE_PAD, 0);
    lv_obj_set_style_pad_ver(parent, BENTO_GAP, 0);
    lv_obj_set_style_pad_row(parent, BENTO_GAP, 0);
    lv_obj_remove_flag(parent, LV_OBJ_FLAG_SCROLLABLE);

    /* Row 1: Hero Left (Clock + Weather) + Hero Right (Today Todo) */
    lv_obj_t *row1 = lv_obj_create(parent);
    if (row1 == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(row1);
    lv_obj_set_size(row1, LV_PCT(100), BENTO_TOP_H);
    lv_obj_set_flex_flow(row1, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row1, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_column(row1, BENTO_GAP, 0);
    lv_obj_remove_flag(row1, LV_OBJ_FLAG_SCROLLABLE);

    if (build_left_column(row1) != ESP_OK || build_today_card(row1) != ESP_OK) {
        return ESP_ERR_NO_MEM;
    }

    /* Row 2: AI Chat / Words / Calendar + Right Utility Stack (WiFi + Settings) */
    lv_obj_t *row2 = lv_obj_create(parent);
    if (row2 == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(row2);
    lv_obj_set_size(row2, LV_PCT(100), BENTO_BOT_H);
    lv_obj_set_flex_flow(row2, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row2, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_column(row2, BENTO_GAP, 0);
    lv_obj_remove_flag(row2, LV_OBJ_FLAG_SCROLLABLE);

    if (build_feature_card(row2, NULL, "AI 助手", true, UI_COLOR_WARNING,
                           UI_PAGE_AI_CHAT, &s_ai_card) != ESP_OK) {
        return ESP_ERR_NO_MEM;
    }
    if (build_feature_card(row2, LV_SYMBOL_EDIT, "单词复习", false, UI_COLOR_ACCENT,
                           UI_PAGE_WORD, &s_word_card) != ESP_OK) {
        return ESP_ERR_NO_MEM;
    }
    if (build_feature_card(row2, LV_SYMBOL_BELL, "日历日程", false, UI_COLOR_TEXT_SUB,
                           UI_PAGE_CALENDAR, &s_cal_card) != ESP_OK) {
        return ESP_ERR_NO_MEM;
    }
    if (build_feature_card(row2, NULL, "站点动态", true, UI_COLOR_TEXT_MUTED,
                           UI_PAGE_SITE, &s_site_card) != ESP_OK) {
        return ESP_ERR_NO_MEM;
    }
    if (build_utility_column(row2) != ESP_OK) {
        return ESP_ERR_NO_MEM;
    }

    (void)ui_event_subscribe(WORD_EVENT, ESP_EVENT_ANY_ID, 0, word_event_cb);
    (void)ui_event_subscribe(SITE_EVENT, ESP_EVENT_ANY_ID, 0, site_event_cb);
    (void)ui_event_subscribe(SCHEDULE_EVENT, ESP_EVENT_ANY_ID, 0, word_event_cb);

    SYS_LOGD(TAG, "home Bento dashboard built (772x412 zero-scroll)");
    return ESP_OK;
}

static esp_err_t home_on_show(void)
{
    s_cards_dirty = true;
    home_refresh();
    return ESP_OK;
}

static esp_err_t home_on_event(int32_t event_id, void *data)
{
    (void)event_id;
    (void)data;
    home_refresh();
    return ESP_OK;
}

static esp_err_t home_on_tick(void)
{
    home_refresh();
    return ESP_OK;
}

const ui_page_t page_home = {
    .id = UI_PAGE_HOME,
    .name = "home",
    .create = home_create,
    .on_show = home_on_show,
    .on_event = home_on_event,
    .on_tick = home_on_tick,
    .tick_period_ms = 1000,
};
