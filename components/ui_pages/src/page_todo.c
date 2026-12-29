/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file page_todo.c
 * @brief Editorial 2-column Bento todo dashboard for 800x480 always-on display.
 *
 * Layout (zero-scroll 772x408 usable canvas, dark-gallery aesthetic matching
 * page_weather.c and page_calendar.c):
 *   - Header (44 px):
 *       [Back] "今日待办"          [全部] [未完成] [今日] [已完成]
 *   - Main Bento Split (flex_grow=1, ~352 px tall):
 *       Left Column (252 px):
 *         1. Clock & Progress Card: giant HH:MM, date + weekday, completion
 *            percentage, hairline progress bar, and open/due-today summary.
 *         2. Next Up Focus Card   : highest-priority open todo with priority
 *            dot, due/priority meta, and one-tap [开始专注] CTA.
 *       Right Bento Card (flex_grow=1, ~508 px):
 *         - Compact list header (active filter title + item count)
 *         - Virtualized scrollable todo rows (prio bar, 44x44 dark checkbox,
 *           title, due pill, sync badge, chevron). Tapping a row opens
 *           page_todo_detail (where focus & delete live).
 *
 * Performance & memory invariants preserved:
 *   - Windowed virtual list (at most TODO_WINDOW_MAX_ROWS live rows)
 *   - Row widgets & snapshot destroyed in on_hide(), rebuilt on_show()
 *   - 1 Hz clock tick with strict minute/day dirty-checking (zero idle redraw)
 *   - No blocking disk/NVS writes in LVGL callbacks
 */

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_heap_caps.h"

#include "pages_internal.h"

#include "focus_service.h"
#include "todo_manager.h"

static const char *TAG = "page_todo";

#define TODO_RENDER_MAX_ROWS 30
#define TODO_ROW_HEIGHT      54
#define TODO_ROW_GAP         6
#define TODO_ROW_PITCH       (TODO_ROW_HEIGHT + TODO_ROW_GAP)
#define TODO_WINDOW_BUFFER   1
#define TODO_WINDOW_MAX_ROWS 9
#define TODO_FALLBACK_VIEW_H 308
#define TODO_FILTER_COUNT    4

static const char *const s_week_names[] = { "日", "一", "二", "三", "四", "五", "六" };

/* ------------------------------------------------------------------------ */
/* State                                                                     */
/* ------------------------------------------------------------------------ */

/* Header filter pills */
static lv_obj_t *s_filter_btn[TODO_FILTER_COUNT];
static int s_filter_index;

/* Left Bento: Clock & Progress card */
static lv_obj_t *s_clock_label;
static lv_obj_t *s_date_label;
static lv_obj_t *s_pct_label;
static lv_obj_t *s_ratio_label;
static lv_obj_t *s_progress_bar;
static lv_obj_t *s_sub_stats;

static bool s_clock_valid;
static int s_last_hour = -1;
static int s_last_min = -1;
static int s_last_mon = -1;
static int s_last_mday = -1;
static int s_last_wday = -1;

static bool s_dash_valid;
static size_t s_dash_total;
static size_t s_dash_done;
static size_t s_dash_pending;
static size_t s_dash_due_today;

/* Left Bento: Next Up card */
static lv_obj_t *s_next_dot;
static lv_obj_t *s_next_meta;
static lv_obj_t *s_next_title;
static lv_obj_t *s_next_btn_label;
static uint32_t s_next_todo_id;
static char s_next_title_cache[TODO_TITLE_MAX];
static char s_next_meta_cache[64];
static uint8_t s_next_dot_state = 0xFF;

/* Right Bento: List card */
static lv_obj_t *s_list_heading;
static lv_obj_t *s_list_count;
static lv_obj_t *s_list;
static lv_obj_t *s_more;
static lv_obj_t *s_empty;

static struct {
    const lv_obj_t *label;
    int filter_index;
    size_t total;
    size_t item_count;
} s_more_key;
static bool s_more_key_valid;

static const struct {
    todo_filter_t filter;
    const char *chip;
    const char *heading;
} s_filter_tabs[TODO_FILTER_COUNT] = {
    { TODO_FILTER_ALL,       "全部",   "全部待办" },
    { TODO_FILTER_OPEN,      "未完成", "待完成" },
    { TODO_FILTER_DUE_TODAY, "今日",   "今日到期" },
    { TODO_FILTER_DONE,      "已完成", "已完成" },
};

typedef struct {
    uint32_t id;
    lv_obj_t *row;
    lv_obj_t *prio;
    lv_obj_t *checkbox;
    lv_obj_t *title;
    lv_obj_t *due;
    lv_obj_t *badge;
    uint8_t done_state;
    uint8_t prio_state;
    uint8_t due_state;
    uint8_t sync_state;
    char due_text[16];

    bool paint_valid;
    uint32_t paint_id;
    int64_t paint_due;
    char paint_title[TODO_TITLE_MAX];
} todo_row_t;

static todo_row_t *s_rows;
static size_t s_rows_cap;
static size_t s_row_count;

static todo_item_t *s_items;
static size_t s_item_count;
static size_t s_win_start;

static lv_obj_t *s_gap_top;
static lv_obj_t *s_gap_bottom;
static int32_t s_gap_top_h = -1;
static int32_t s_gap_bottom_h = -1;
static int32_t s_view_h;
static int32_t s_row_h = TODO_ROW_HEIGHT;
static int32_t s_scroll_y;

static int32_t row_pitch(void)
{
    return (s_row_h > 0) ? (s_row_h + TODO_ROW_GAP) : TODO_ROW_PITCH;
}

static bool rows_reserve(size_t need)
{
    if (s_rows_cap >= need) {
        return true;
    }
    if (need > TODO_MAX_ITEMS) {
        need = TODO_MAX_ITEMS;
    }

    todo_row_t *grown = heap_caps_malloc_prefer(need * sizeof(todo_row_t), 2,
                                                MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (grown == NULL) {
        SYS_LOGE(TAG, "cannot allocate %u row slots", (unsigned)need);
        return false;
    }
    if (s_rows != NULL) {
        const size_t keep = (s_row_count < need) ? s_row_count : need;
        memcpy(grown, s_rows, keep * sizeof(todo_row_t));
        if (need > keep) {
            memset(grown + keep, 0, (need - keep) * sizeof(todo_row_t));
        }
        heap_caps_free(s_rows);
    }
    s_rows = grown;
    s_rows_cap = need;
    return true;
}

static void label_set_if_diff(lv_obj_t *label, const char *text)
{
    if (label == NULL || text == NULL) {
        return;
    }
    if (strcmp(lv_label_get_text(label), text) != 0) {
        lv_label_set_text(label, text);
    }
}

static const char *priority_name(uint8_t priority)
{
    if (priority >= 2) {
        return "紧急";
    }
    if (priority == 1) {
        return "重要";
    }
    return "普通";
}

static todo_due_bucket_t due_badge_text(int64_t due_ts, char *out, size_t out_len,
                                        lv_color_t *color)
{
    switch (todo_due_bucket(due_ts)) {
    case TODO_DUE_OVERDUE:
        strlcpy(out, "逾期", out_len);
        *color = UI_COLOR_DANGER;
        return TODO_DUE_OVERDUE;
    case TODO_DUE_TODAY:
        strlcpy(out, "今天", out_len);
        *color = UI_COLOR_WARNING;
        return TODO_DUE_TODAY;
    case TODO_DUE_TOMORROW:
        strlcpy(out, "明天", out_len);
        *color = UI_COLOR_ACCENT;
        return TODO_DUE_TOMORROW;
    case TODO_DUE_LATER: {
        const time_t due = (time_t)due_ts;
        struct tm tm_due;
        if (localtime_r(&due, &tm_due) == NULL) {
            strlcpy(out, "稍后", out_len);
        } else {
            int mon = tm_due.tm_mon + 1;
            int day = tm_due.tm_mday;
            if (mon < 1) mon = 1;
            if (mon > 12) mon = 12;
            if (day < 1) day = 1;
            if (day > 31) day = 31;
            char tmp[16];
            snprintf(tmp, sizeof(tmp), "%d月%d日", mon, day);
            strlcpy(out, tmp, out_len);
        }
        *color = UI_COLOR_TEXT_MUTED;
        return TODO_DUE_LATER;
    }
    case TODO_DUE_NONE:
    default:
        out[0] = '\0';
        *color = UI_COLOR_TEXT_MUTED;
        return TODO_DUE_NONE;
    }
}

/* ------------------------------------------------------------------------ */
/* Left Bento: Clock, Progress, Next Up                                      */
/* ------------------------------------------------------------------------ */

static void clock_refresh(bool force)
{
    if (s_clock_label == NULL || s_date_label == NULL) {
        return;
    }
    if (!sys_time_synced()) {
        if (force || s_clock_valid) {
            s_clock_valid = false;
            s_last_hour = -1;
            s_last_min = -1;
            s_last_mon = -1;
            s_last_mday = -1;
            s_last_wday = -1;
            label_set_if_diff(s_clock_label, "--:--");
            label_set_if_diff(s_date_label, "等待网络校时");
        }
        return;
    }

    const time_t now = (time_t)sys_time_ts();
    struct tm lt;
    if (localtime_r(&now, &lt) == NULL) {
        return;
    }

    if (force || !s_clock_valid || lt.tm_hour != s_last_hour || lt.tm_min != s_last_min) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%02d:%02d", lt.tm_hour, lt.tm_min);
        label_set_if_diff(s_clock_label, buf);
        s_last_hour = lt.tm_hour;
        s_last_min = lt.tm_min;
    }

    if (force || !s_clock_valid || lt.tm_mon != s_last_mon ||
        lt.tm_mday != s_last_mday || lt.tm_wday != s_last_wday) {
        const char *wd = (lt.tm_wday >= 0 && lt.tm_wday < 7) ? s_week_names[lt.tm_wday] : "?";
        char date_buf[32];
        snprintf(date_buf, sizeof(date_buf), "%d月%d日 · 周%s",
                 lt.tm_mon + 1, lt.tm_mday, wd);
        label_set_if_diff(s_date_label, date_buf);
        s_last_mon = lt.tm_mon;
        s_last_mday = lt.tm_mday;
        s_last_wday = lt.tm_wday;
    }
    s_clock_valid = true;
}

static void dashboard_refresh(void)
{
    todo_stats_t stats;
    if (todo_stats(&stats) != ESP_OK) {
        return;
    }
    const size_t due_today = todo_count_due_today();

    if (s_dash_valid && s_dash_total == stats.total && s_dash_done == stats.done &&
        s_dash_pending == stats.pending && s_dash_due_today == due_today) {
        return;
    }
    s_dash_valid = true;
    s_dash_total = stats.total;
    s_dash_done = stats.done;
    s_dash_pending = stats.pending;
    s_dash_due_today = due_today;

    const int32_t pct = (stats.total > 0)
                            ? (int32_t)((stats.done * 100u) / stats.total)
                            : 100;
    const bool all_done = (stats.total > 0 && stats.done == stats.total);

    if (s_pct_label != NULL) {
        char pct_buf[16];
        if (stats.total == 0) {
            strlcpy(pct_buf, "0%", sizeof(pct_buf));
        } else {
            snprintf(pct_buf, sizeof(pct_buf), "%ld%%", (long)pct);
        }
        label_set_if_diff(s_pct_label, pct_buf);
        lv_obj_set_style_text_color(s_pct_label,
                                    all_done ? UI_COLOR_SUCCESS : UI_COLOR_TEXT, 0);
    }

    if (s_ratio_label != NULL) {
        char ratio_buf[32];
        snprintf(ratio_buf, sizeof(ratio_buf), "%u / %u 项",
                 (unsigned)stats.done, (unsigned)stats.total);
        label_set_if_diff(s_ratio_label, ratio_buf);
    }

    if (s_progress_bar != NULL) {
        const int32_t bar_val = (stats.total == 0) ? 0 : pct;
        if (lv_bar_get_value(s_progress_bar) != bar_val) {
            lv_bar_set_value(s_progress_bar, bar_val, LV_ANIM_OFF);
        }
        lv_obj_set_style_bg_color(s_progress_bar,
                                  all_done ? UI_COLOR_SUCCESS : UI_COLOR_PRIMARY,
                                  LV_PART_INDICATOR);
    }

    if (s_sub_stats != NULL) {
        const size_t open = (stats.total >= stats.done) ? (stats.total - stats.done) : 0;
        char sub_buf[64];
        if (stats.pending > 0) {
            snprintf(sub_buf, sizeof(sub_buf), "待办 %u · 待同步 %u",
                     (unsigned)open, (unsigned)stats.pending);
            lv_obj_set_style_text_color(s_sub_stats, UI_COLOR_WARNING, 0);
        } else if (due_today > 0) {
            snprintf(sub_buf, sizeof(sub_buf), "待办 %u · 今日到期 %u",
                     (unsigned)open, (unsigned)due_today);
            lv_obj_set_style_text_color(s_sub_stats, UI_COLOR_TEXT_SUB, 0);
        } else {
            snprintf(sub_buf, sizeof(sub_buf), "剩余待办 %u 项", (unsigned)open);
            lv_obj_set_style_text_color(s_sub_stats, UI_COLOR_TEXT_MUTED, 0);
        }
        label_set_if_diff(s_sub_stats, sub_buf);
    }
}

static void next_up_apply(const todo_item_t *top)
{
    if (s_next_title == NULL) {
        return;
    }

    if (top == NULL) {
        s_next_todo_id = 0;
        if (s_next_dot_state != 0) {
            s_next_dot_state = 0;
            if (s_next_dot != NULL) {
                lv_obj_set_style_bg_color(s_next_dot, UI_COLOR_SUCCESS, 0);
            }
        }
        if (strcmp(s_next_title_cache, "今日任务已全部清空") != 0) {
            strlcpy(s_next_title_cache, "今日任务已全部清空", sizeof(s_next_title_cache));
            lv_label_set_text(s_next_title, s_next_title_cache);
            lv_obj_set_style_text_color(s_next_title, UI_COLOR_TEXT_SUB, 0);
        }
        if (strcmp(s_next_meta_cache, "全部完成") != 0) {
            strlcpy(s_next_meta_cache, "全部完成", sizeof(s_next_meta_cache));
            label_set_if_diff(s_next_meta, s_next_meta_cache);
            if (s_next_meta != NULL) {
                lv_obj_set_style_text_color(s_next_meta, UI_COLOR_SUCCESS, 0);
            }
        }
        label_set_if_diff(s_next_btn_label, "自由专注");
        return;
    }

    s_next_todo_id = top->id;

    const uint8_t dot_kind = (top->priority >= 2) ? 3u : ((top->priority == 1) ? 2u : 1u);
    if (s_next_dot_state != dot_kind) {
        s_next_dot_state = dot_kind;
        if (s_next_dot != NULL) {
            const lv_color_t c = (dot_kind == 3u)
                                     ? UI_COLOR_DANGER
                                     : ((dot_kind == 2u) ? UI_COLOR_WARNING : UI_COLOR_ACCENT);
            lv_obj_set_style_bg_color(s_next_dot, c, 0);
        }
    }

    if (strcmp(s_next_title_cache, top->title) != 0) {
        strlcpy(s_next_title_cache, top->title, sizeof(s_next_title_cache));
        lv_label_set_text(s_next_title, s_next_title_cache);
        lv_obj_set_style_text_color(s_next_title, UI_COLOR_TEXT, 0);
    }

    char due_str[16];
    lv_color_t due_color;
    const todo_due_bucket_t bucket =
        due_badge_text(top->due_ts, due_str, sizeof(due_str), &due_color);
    char meta[64];
    if (bucket != TODO_DUE_NONE) {
        snprintf(meta, sizeof(meta), "%s · %s", priority_name(top->priority), due_str);
    } else {
        snprintf(meta, sizeof(meta), "优先级 %s", priority_name(top->priority));
    }
    if (strcmp(s_next_meta_cache, meta) != 0) {
        strlcpy(s_next_meta_cache, meta, sizeof(s_next_meta_cache));
        label_set_if_diff(s_next_meta, s_next_meta_cache);
        if (s_next_meta != NULL) {
            const lv_color_t mc = (bucket == TODO_DUE_OVERDUE)
                                      ? UI_COLOR_DANGER
                                      : ((bucket == TODO_DUE_TODAY) ? UI_COLOR_WARNING
                                                                    : UI_COLOR_TEXT_MUTED);
            lv_obj_set_style_text_color(s_next_meta, mc, 0);
        }
    }
    label_set_if_diff(s_next_btn_label, "开始专注");
}

static void next_focus_cb(lv_event_t *e)
{
    (void)e;
    if (s_next_todo_id != 0) {
        todo_item_t item;
        if (todo_get(s_next_todo_id, &item) == ESP_OK && !item.done) {
            (void)focus_start(0, FOCUS_PHASE_WORK, item.id, item.title);
            (void)ui_nav_push(UI_PAGE_FOCUS);
            return;
        }
    }
    (void)focus_start(0, FOCUS_PHASE_WORK, 0, NULL);
    (void)ui_nav_push(UI_PAGE_FOCUS);
}

/* ------------------------------------------------------------------------ */
/* Row helpers (virtualized right Bento list)                                */
/* ------------------------------------------------------------------------ */

static uint32_t row_event_id(lv_event_t *e)
{
    const size_t slot = (size_t)(uintptr_t)lv_event_get_user_data(e);
    if (s_rows == NULL || slot >= s_row_count) {
        return 0;
    }
    return s_rows[slot].id;
}

static void row_open_cb(lv_event_t *e)
{
    const uint32_t id = row_event_id(e);
    if (id == 0) {
        return;
    }
    page_todo_detail_set_id(id);
    (void)ui_nav_push(UI_PAGE_TODO_DETAIL);
}

static void row_toggle_cb(lv_event_t *e)
{
    lv_obj_t *checkbox = lv_event_get_target(e);
    const uint32_t id = row_event_id(e);
    if (id == 0) {
        return;
    }
    const bool done = lv_obj_has_state(checkbox, LV_STATE_CHECKED);

    esp_err_t err = todo_set_done(id, done);
    if (err != ESP_OK) {
        if (done) {
            lv_obj_remove_state(checkbox, LV_STATE_CHECKED);
        } else {
            lv_obj_add_state(checkbox, LV_STATE_CHECKED);
        }
        ui_toast("操作失败：%s", esp_err_to_name(err));
    }
}

static void row_apply(todo_row_t *r, const todo_item_t *item)
{
    const bool done = item->done;
    const uint8_t prio = (item->priority >= 2) ? 2u : ((item->priority == 1) ? 1u : 0u);
    const uint8_t sync = (item->sync_state == TODO_SYNC_OK)
                             ? 0u
                             : ((item->sync_state == TODO_SYNC_FAILED) ? 2u : 1u);

    if (r->paint_valid && r->paint_id == item->id && r->done_state == (done ? 1u : 0u) &&
        r->prio_state == prio && r->sync_state == sync && r->paint_due == item->due_ts &&
        r->due_state == (uint8_t)todo_due_bucket(item->due_ts) &&
        strcmp(r->paint_title, item->title) == 0) {
        return;
    }

    if (!r->paint_valid || r->done_state != (done ? 1u : 0u)) {
        if (done) {
            lv_obj_add_state(r->checkbox, LV_STATE_CHECKED);
        } else {
            lv_obj_remove_state(r->checkbox, LV_STATE_CHECKED);
        }
        lv_obj_set_style_text_color(r->title, done ? UI_COLOR_TEXT_MUTED : UI_COLOR_TEXT, 0);
        r->done_state = done ? 1u : 0u;
    }

    char want[192];
    if (done) {
        snprintf(want, sizeof(want), "✓ %s", item->title);
    } else {
        snprintf(want, sizeof(want), "%s", item->title);
    }
    if (strcmp(want, lv_label_get_text(r->title)) != 0) {
        lv_label_set_text(r->title, want);
    }

    if (!r->paint_valid || r->prio_state != prio) {
        switch (prio) {
        case 2:
            lv_obj_set_style_bg_color(r->prio, UI_COLOR_DANGER, 0);
            lv_obj_set_style_bg_opa(r->prio, LV_OPA_COVER, 0);
            break;
        case 1:
            lv_obj_set_style_bg_color(r->prio, UI_COLOR_WARNING, 0);
            lv_obj_set_style_bg_opa(r->prio, LV_OPA_COVER, 0);
            break;
        default:
            lv_obj_set_style_bg_opa(r->prio, LV_OPA_TRANSP, 0);
            break;
        }
        r->prio_state = prio;
    }

    char due_text[16];
    lv_color_t due_color;
    const todo_due_bucket_t bucket =
        due_badge_text(item->due_ts, due_text, sizeof(due_text), &due_color);
    if (bucket == TODO_DUE_NONE) {
        if (r->due_state != 0) {
            lv_obj_add_flag(r->due, LV_OBJ_FLAG_HIDDEN);
            r->due_state = 0;
            r->due_text[0] = '\0';
        }
    } else {
        if (strcmp(due_text, r->due_text) != 0) {
            lv_label_set_text(r->due, due_text);
            strlcpy(r->due_text, due_text, sizeof(r->due_text));
        }
        if (r->due_state != (uint8_t)bucket) {
            lv_obj_set_style_text_color(r->due, due_color, 0);
            lv_obj_set_style_border_color(r->due, due_color, 0);
            if (r->due_state == 0) {
                lv_obj_remove_flag(r->due, LV_OBJ_FLAG_HIDDEN);
            }
            r->due_state = (uint8_t)bucket;
        }
    }

    if (item->sync_state != TODO_SYNC_OK) {
        const char *text = (item->sync_state == TODO_SYNC_FAILED) ? "失败" : "待同步";
        const uint8_t state = (item->sync_state == TODO_SYNC_FAILED) ? 2u : 1u;
        if (strcmp(text, lv_label_get_text(r->badge)) != 0) {
            lv_label_set_text(r->badge, text);
        }
        if (r->sync_state != state) {
            lv_obj_set_style_text_color(r->badge,
                                        (state == 2u) ? UI_COLOR_DANGER : UI_COLOR_WARNING, 0);
            if (r->sync_state == 0) {
                lv_obj_remove_flag(r->badge, LV_OBJ_FLAG_HIDDEN);
            }
            r->sync_state = state;
        }
    } else if (r->sync_state != 0) {
        lv_obj_add_flag(r->badge, LV_OBJ_FLAG_HIDDEN);
        r->sync_state = 0;
    }

    r->paint_id = item->id;
    r->paint_due = item->due_ts;
    strlcpy(r->paint_title, item->title, sizeof(r->paint_title));
    r->paint_valid = true;
}

static bool row_create(const todo_item_t *item, size_t slot)
{
    if (s_rows == NULL || slot >= s_rows_cap) {
        return false;
    }
    todo_row_t *r = &s_rows[slot];
    memset(r, 0, sizeof(*r));
    r->id = item->id;

    lv_obj_t *row = lv_obj_create(s_list);
    if (row == NULL) {
        return false;
    }
    r->row = row;
    lv_obj_remove_style_all(row);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, TODO_ROW_HEIGHT);
    lv_obj_set_style_bg_color(row, UI_COLOR_PILL_BG, 0);
    lv_obj_set_style_bg_color(row, UI_COLOR_SURFACE_ALT, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(row, 1, 0);
    lv_obj_set_style_border_color(row, UI_COLOR_BORDER, 0);
    lv_obj_set_style_border_color(row, UI_COLOR_BORDER_STRONG, LV_STATE_PRESSED);
    lv_obj_set_style_border_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(row, 12, 0);
    lv_obj_set_style_pad_hor(row, 12, 0);
    lv_obj_set_style_pad_ver(row, 4, 0);
    lv_obj_set_style_pad_column(row, 10, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);

    /* Priority hairline bar */
    lv_obj_t *prio = lv_obj_create(row);
    if (prio == NULL) {
        goto fail;
    }
    r->prio = prio;
    lv_obj_remove_style_all(prio);
    lv_obj_set_size(prio, 3, 24);
    lv_obj_set_style_radius(prio, 2, 0);
    lv_obj_set_style_bg_opa(prio, LV_OPA_TRANSP, 0);
    lv_obj_remove_flag(prio, LV_OBJ_FLAG_SCROLLABLE);

    /* 44x44 dark-gallery checkbox */
    lv_obj_t *checkbox = lv_checkbox_create(row);
    if (checkbox == NULL) {
        goto fail;
    }
    r->checkbox = checkbox;
    lv_checkbox_set_text(checkbox, "");
    lv_obj_set_size(checkbox, UI_TOUCH_MIN, UI_TOUCH_MIN);
    lv_obj_set_style_bg_color(checkbox, UI_COLOR_BG, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(checkbox, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_border_width(checkbox, 2, LV_PART_INDICATOR);
    lv_obj_set_style_border_color(checkbox, UI_COLOR_BORDER_STRONG, LV_PART_INDICATOR);
    lv_obj_set_style_radius(checkbox, 6, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(checkbox, UI_COLOR_PRIMARY, LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_border_color(checkbox, UI_COLOR_PRIMARY, LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_text_color(checkbox, UI_COLOR_ON_PRIMARY, LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_add_flag(checkbox, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(checkbox, row_toggle_cb, LV_EVENT_VALUE_CHANGED,
                        (void *)(uintptr_t)slot);

    /* Title */
    lv_obj_t *title = lv_label_create(row);
    if (title == NULL) {
        goto fail;
    }
    r->title = title;
    lv_obj_set_flex_grow(title, 1);
    lv_label_set_long_mode(title, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(title, ui_font(UI_FONT_BODY), 0);

    /* Due pill */
    lv_obj_t *due = lv_label_create(row);
    if (due == NULL) {
        goto fail;
    }
    r->due = due;
    lv_obj_set_style_text_font(due, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(due, UI_COLOR_TEXT_MUTED, 0);
    lv_obj_set_style_border_width(due, 1, 0);
    lv_obj_set_style_border_opa(due, LV_OPA_50, 0);
    lv_obj_set_style_border_color(due, UI_COLOR_BORDER_STRONG, 0);
    lv_obj_set_style_radius(due, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(due, 8, 0);
    lv_obj_set_style_pad_ver(due, 2, 0);
    lv_obj_add_flag(due, LV_OBJ_FLAG_HIDDEN);

    /* Sync badge */
    lv_obj_t *badge = lv_label_create(row);
    if (badge == NULL) {
        goto fail;
    }
    r->badge = badge;
    lv_obj_set_style_text_font(badge, ui_font(UI_FONT_SMALL), 0);
    lv_obj_add_flag(badge, LV_OBJ_FLAG_HIDDEN);

    /* Subtle detail chevron */
    lv_obj_t *chev = lv_label_create(row);
    if (chev != NULL) {
        lv_label_set_text(chev, LV_SYMBOL_RIGHT);
        lv_obj_set_style_text_font(chev, ui_font(UI_FONT_SMALL), 0);
        lv_obj_set_style_text_color(chev, UI_COLOR_CHEVRON, 0);
    }

    lv_obj_add_flag(title, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(title, row_open_cb, LV_EVENT_SHORT_CLICKED, (void *)(uintptr_t)slot);
    lv_obj_add_event_cb(row, row_open_cb, LV_EVENT_SHORT_CLICKED, (void *)(uintptr_t)slot);

    row_apply(r, item);
    return true;

fail:
    if (r->row != NULL) {
        lv_obj_delete(r->row);
        r->row = NULL;
    }
    return false;
}

static void rows_clear(void)
{
    if (s_rows != NULL) {
        for (size_t i = 0; i < s_row_count; i++) {
            if (s_rows[i].row != NULL) {
                lv_obj_delete(s_rows[i].row);
            }
        }
        memset(s_rows, 0, s_row_count * sizeof(todo_row_t));
    }
    s_row_count = 0;
    s_win_start = 0;
    if (s_empty != NULL) {
        lv_obj_delete(s_empty);
        s_empty = NULL;
    }
}

static void list_empty_show(void)
{
    if (s_list == NULL || s_empty != NULL) {
        return;
    }
    s_empty = lv_label_create(s_list);
    if (s_empty == NULL) {
        return;
    }
    const char *msg = (s_filter_index == 2)
                          ? "今日没有到期任务\n享受专注时光"
                          : ((s_filter_index == 3)
                                 ? "暂无已完成任务"
                                 : "还没有待办事项\n可通过语音或网页端添加");
    lv_label_set_text(s_empty, msg);
    lv_obj_set_width(s_empty, LV_PCT(100));
    lv_obj_set_style_text_font(s_empty, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(s_empty, UI_COLOR_TEXT_MUTED, 0);
    lv_obj_set_style_text_align(s_empty, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(s_empty, 64, 0);
}

static lv_obj_t *gap_create(void)
{
    lv_obj_t *gap = lv_obj_create(s_list);
    if (gap == NULL) {
        return NULL;
    }
    lv_obj_remove_style_all(gap);
    lv_obj_set_width(gap, LV_PCT(100));
    lv_obj_set_height(gap, 0);
    lv_obj_remove_flag(gap, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(gap, LV_OBJ_FLAG_HIDDEN);
    return gap;
}

static void window_gaps(size_t start, size_t slots, size_t total)
{
    if (s_gap_top == NULL || s_gap_bottom == NULL) {
        return;
    }

    if (slots == 0 || total == 0) {
        if (!lv_obj_has_flag(s_gap_top, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_add_flag(s_gap_top, LV_OBJ_FLAG_HIDDEN);
        }
        if (!lv_obj_has_flag(s_gap_bottom, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_add_flag(s_gap_bottom, LV_OBJ_FLAG_HIDDEN);
        }
        s_gap_top_h = -1;
        s_gap_bottom_h = -1;
        return;
    }

    if (start > 0) {
        const int32_t h = (int32_t)(start * (size_t)row_pitch()) - TODO_ROW_GAP;
        if (lv_obj_has_flag(s_gap_top, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_remove_flag(s_gap_top, LV_OBJ_FLAG_HIDDEN);
        }
        if (h != s_gap_top_h) {
            s_gap_top_h = h;
            lv_obj_set_height(s_gap_top, h);
        }
    } else {
        if (!lv_obj_has_flag(s_gap_top, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_add_flag(s_gap_top, LV_OBJ_FLAG_HIDDEN);
        }
        s_gap_top_h = -1;
    }

    const size_t rest = total - start - slots;
    if (rest > 0) {
        const int32_t h = (int32_t)(rest * (size_t)row_pitch()) - TODO_ROW_GAP;
        if (lv_obj_has_flag(s_gap_bottom, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_remove_flag(s_gap_bottom, LV_OBJ_FLAG_HIDDEN);
        }
        if (h != s_gap_bottom_h) {
            s_gap_bottom_h = h;
            lv_obj_set_height(s_gap_bottom, h);
        }
    } else {
        if (!lv_obj_has_flag(s_gap_bottom, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_add_flag(s_gap_bottom, LV_OBJ_FLAG_HIDDEN);
        }
        s_gap_bottom_h = -1;
    }
}

static void window_paint(size_t start, size_t slots, size_t total)
{
    for (size_t i = 0; i < slots; i++) {
        const size_t idx = start + i;
        if (idx >= total || s_items == NULL) {
            break;
        }
        todo_row_t *r = &s_rows[i];
        r->id = s_items[idx].id;
        row_apply(r, &s_items[idx]);
    }
}

static void render_window(bool measure)
{
    if (s_list == NULL || s_items == NULL) {
        return;
    }

    const size_t total = (s_item_count > TODO_RENDER_MAX_ROWS) ? TODO_RENDER_MAX_ROWS : s_item_count;

    if (s_more != NULL) {
        const bool more_same = s_more_key_valid && s_more_key.label == s_more &&
                               s_more_key.filter_index == s_filter_index &&
                               s_more_key.total == total &&
                               s_more_key.item_count == s_item_count;
        if (!more_same) {
            if (s_item_count > total) {
                char buf[96];
                snprintf(buf, sizeof(buf), "还有 %u 条未显示（可在网页端查看全部）",
                         (unsigned)(s_item_count - total));
                label_set_if_diff(s_more, buf);
                if (lv_obj_has_flag(s_more, LV_OBJ_FLAG_HIDDEN)) {
                    lv_obj_remove_flag(s_more, LV_OBJ_FLAG_HIDDEN);
                }
            } else {
                label_set_if_diff(s_more, "");
                if (!lv_obj_has_flag(s_more, LV_OBJ_FLAG_HIDDEN)) {
                    lv_obj_add_flag(s_more, LV_OBJ_FLAG_HIDDEN);
                }
            }
            s_more_key.label = s_more;
            s_more_key.filter_index = s_filter_index;
            s_more_key.total = total;
            s_more_key.item_count = s_item_count;
            s_more_key_valid = true;
        }
    }

    if (total == 0) {
        if (s_row_count != 0) {
            rows_clear();
        }
        window_gaps(0, 0, 0);
        if (s_empty != NULL) {
            lv_obj_delete(s_empty);
            s_empty = NULL;
        }
        list_empty_show();
        return;
    }

    if (s_empty != NULL) {
        lv_obj_delete(s_empty);
        s_empty = NULL;
    }

    if (measure) {
        lv_obj_update_layout(s_list);
        const int32_t h = lv_obj_get_height(s_list);
        if (h > 0) {
            s_view_h = h;
        }
        if (s_row_count > 0 && s_rows[0].row != NULL) {
            const int32_t rh = lv_obj_get_height(s_rows[0].row);
            if (rh > 0) {
                s_row_h = rh;
            }
        }
    }
    if (s_view_h <= 0) {
        s_view_h = TODO_FALLBACK_VIEW_H;
    }

    size_t visible = (size_t)((s_view_h + row_pitch() - 1) / row_pitch());
    size_t win = visible + 2 * TODO_WINDOW_BUFFER;
    if (win > TODO_WINDOW_MAX_ROWS) {
        win = TODO_WINDOW_MAX_ROWS;
    }
    size_t slots = (win < total) ? win : total;

    size_t first = 0;
    const int32_t scroll_y = lv_obj_get_scroll_y(s_list);
    if (scroll_y > 0) {
        first = (size_t)(scroll_y / row_pitch());
    }
    size_t start = (first > TODO_WINDOW_BUFFER) ? first - TODO_WINDOW_BUFFER : 0;
    if (start + slots > total) {
        start = total - slots;
    }

    if (measure) {
        if (slots != s_row_count) {
            rows_clear();
            if (!rows_reserve(slots)) {
                return;
            }
            for (size_t i = 0; i < slots; i++) {
                if (!row_create(&s_items[start + i], i)) {
                    ui_toast("列表显示不完整：内存不足");
                    break;
                }
                s_row_count++;
            }
            if (s_gap_bottom != NULL) {
                lv_obj_move_to_index(s_gap_bottom, -1);
            }
        }
    } else {
        if (s_row_count == 0) {
            return;
        }
        if (start + s_row_count > total) {
            start = total - s_row_count;
        }
        if (start == s_win_start) {
            return;
        }
    }

    s_win_start = start;
    window_gaps(start, s_row_count, total);
    window_paint(start, s_row_count, total);
}

/* ------------------------------------------------------------------------ */
/* Filter pills & refresh                                                    */
/* ------------------------------------------------------------------------ */

static void refresh(void);

static void filter_chip_style(lv_obj_t *btn, bool selected)
{
    if (btn == NULL) {
        return;
    }
    page_style_button(btn,
                      selected ? UI_COLOR_PRIMARY : UI_COLOR_SURFACE,
                      selected ? UI_COLOR_ON_PRIMARY : UI_COLOR_TEXT_SUB,
                      true);
    lv_obj_t *lbl = lv_obj_get_child(btn, 0);
    if (lbl != NULL) {
        lv_obj_set_style_text_color(lbl,
                                    selected ? UI_COLOR_ON_PRIMARY : UI_COLOR_TEXT_SUB, 0);
    }
}

static void filter_tab_cb(lv_event_t *e)
{
    const int index = (int)(intptr_t)lv_event_get_user_data(e);
    if (index < 0 || index >= TODO_FILTER_COUNT || index == s_filter_index) {
        return;
    }

    filter_chip_style(s_filter_btn[s_filter_index], false);
    s_filter_index = index;
    filter_chip_style(s_filter_btn[s_filter_index], true);

    if (s_list != NULL) {
        lv_obj_scroll_to_y(s_list, 0, LV_ANIM_OFF);
    }
    s_scroll_y = 0;
    refresh();
}

static void refresh(void)
{
    todo_item_t *items = NULL;
    size_t count = 0;
    if (todo_list_filtered(s_filter_tabs[s_filter_index].filter, &items, &count) != ESP_OK) {
        return;
    }

    dashboard_refresh();

    /* Update Right Bento header */
    label_set_if_diff(s_list_heading, s_filter_tabs[s_filter_index].heading);
    if (s_list_count != NULL) {
        char cnt_buf[24];
        snprintf(cnt_buf, sizeof(cnt_buf), "%u 项", (unsigned)count);
        label_set_if_diff(s_list_count, cnt_buf);
    }

    /* Update Left Bento "Next Up" card with top open todo */
    const todo_item_t *top_open = NULL;
    todo_item_t *open_tmp = NULL;
    size_t open_cnt = 0;
    if (s_filter_index == 0 || s_filter_index == 1) {
        /* ALL & OPEN are already sorted with open items first. */
        if (count > 0 && !items[0].done) {
            top_open = &items[0];
        }
    } else {
        if (todo_list_filtered(TODO_FILTER_OPEN, &open_tmp, &open_cnt) == ESP_OK &&
            open_cnt > 0) {
            top_open = &open_tmp[0];
        }
    }
    next_up_apply(top_open);
    if (open_tmp != NULL) {
        todo_free_list(open_tmp);
    }

    if (s_items != NULL) {
        todo_free_list(s_items);
    }
    s_items = items;
    s_item_count = count;

    render_window(true);
}

static void list_scroll_cb(lv_event_t *e)
{
    (void)e;
    render_window(false);
}

/* ------------------------------------------------------------------------ */
/* Page lifecycle                                                            */
/* ------------------------------------------------------------------------ */

static void voice_add_todo_cb(lv_event_t *e)
{
    (void)e;
    page_ai_chat_request_voice_todo();
    (void)ui_nav_push(UI_PAGE_AI_CHAT);
}

static esp_err_t todo_create(lv_obj_t *parent)
{
    /* Zero-scroll editorial canvas: only the right todo list scrolls. */
    lv_obj_remove_flag(parent, LV_OBJ_FLAG_SCROLLABLE);

    /* ---- Header: [Back] "今日待办"   [语音新增] [全部] [未完成] [今日] [已完成] ---- */
    lv_obj_t *hdr = page_header_create(parent, "今日待办");
    if (hdr == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_set_style_pad_column(hdr, 8, 0);

    lv_obj_t *voice_btn = lv_button_create(hdr);
    if (voice_btn != NULL) {
        lv_obj_set_height(voice_btn, UI_TOUCH_MIN);
        lv_obj_set_width(voice_btn, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_hor(voice_btn, 12, 0);
        page_style_button(voice_btn, UI_COLOR_SURFACE_ALT, UI_COLOR_ACCENT, true);
        lv_obj_set_style_border_color(voice_btn, UI_COLOR_ACCENT, 0);
        lv_obj_t *vl = lv_label_create(voice_btn);
        lv_label_set_text(vl, LV_SYMBOL_AUDIO " 语音新增");
        lv_obj_set_style_text_font(vl, ui_font(UI_FONT_SMALL), 0);
        lv_obj_set_style_text_color(vl, UI_COLOR_ACCENT, 0);
        lv_obj_center(vl);
        lv_obj_add_event_cb(voice_btn, voice_add_todo_cb, LV_EVENT_CLICKED, NULL);
    }

    for (int i = 0; i < TODO_FILTER_COUNT; i++) {
        lv_obj_t *btn = lv_button_create(hdr);
        if (btn == NULL) {
            continue;
        }
        s_filter_btn[i] = btn;
        lv_obj_set_height(btn, UI_TOUCH_MIN);
        lv_obj_set_width(btn, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_hor(btn, 14, 0);

        lv_obj_t *lbl = lv_label_create(btn);
        lv_label_set_text(lbl, s_filter_tabs[i].chip);
        lv_obj_set_style_text_font(lbl, ui_font(UI_FONT_SMALL), 0);
        lv_obj_center(lbl);

        lv_obj_add_event_cb(btn, filter_tab_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        filter_chip_style(btn, i == s_filter_index);
    }

    /* ---- Main 2-column Bento row ---- */
    lv_obj_t *bento = lv_obj_create(parent);
    if (bento == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(bento);
    lv_obj_set_width(bento, LV_PCT(100));
    lv_obj_set_flex_grow(bento, 1);
    lv_obj_set_flex_flow(bento, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(bento, UI_PAGE_GAP, 0);
    lv_obj_remove_flag(bento, LV_OBJ_FLAG_SCROLLABLE);

    /* ==== Left Column (252 px): Clock/Progress + Next Up ==== */
    lv_obj_t *left = lv_obj_create(bento);
    if (left == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(left);
    lv_obj_set_width(left, 252);
    lv_obj_set_height(left, LV_PCT(100));
    lv_obj_set_flex_flow(left, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(left, UI_PAGE_GAP, 0);
    lv_obj_remove_flag(left, LV_OBJ_FLAG_SCROLLABLE);

    /* Card 1: Clock & Progress */
    lv_obj_t *dash = lv_obj_create(left);
    if (dash == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(dash);
    lv_obj_set_width(dash, LV_PCT(100));
    lv_obj_set_height(dash, LV_SIZE_CONTENT);
    page_style_surface(dash, UI_CARD_RADIUS);
    lv_obj_set_style_pad_hor(dash, 16, 0);
    lv_obj_set_style_pad_ver(dash, 14, 0);
    lv_obj_set_style_pad_row(dash, 6, 0);
    lv_obj_set_flex_flow(dash, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(dash, LV_OBJ_FLAG_SCROLLABLE);

    s_clock_label = lv_label_create(dash);
    lv_label_set_text(s_clock_label, "--:--");
    lv_obj_set_style_text_font(s_clock_label, ui_font(UI_FONT_HUGE), 0);
    lv_obj_set_style_text_color(s_clock_label, UI_COLOR_TEXT, 0);

    s_date_label = lv_label_create(dash);
    lv_label_set_text(s_date_label, "等待网络校时");
    lv_obj_set_style_text_font(s_date_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_date_label, UI_COLOR_TEXT_SUB, 0);

    lv_obj_t *divider = lv_obj_create(dash);
    lv_obj_remove_style_all(divider);
    lv_obj_set_size(divider, LV_PCT(100), 1);
    lv_obj_set_style_bg_color(divider, UI_COLOR_BORDER, 0);
    lv_obj_set_style_bg_opa(divider, LV_OPA_COVER, 0);
    lv_obj_set_style_margin_ver(divider, 4, 0);

    lv_obj_t *prog_hdr = lv_obj_create(dash);
    lv_obj_remove_style_all(prog_hdr);
    lv_obj_set_width(prog_hdr, LV_PCT(100));
    lv_obj_set_height(prog_hdr, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(prog_hdr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(prog_hdr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_END,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(prog_hdr, LV_OBJ_FLAG_SCROLLABLE);

    s_pct_label = lv_label_create(prog_hdr);
    lv_label_set_text(s_pct_label, "0%");
    lv_obj_set_style_text_font(s_pct_label, ui_font(UI_FONT_TITLE), 0);
    lv_obj_set_style_text_color(s_pct_label, UI_COLOR_TEXT, 0);

    s_ratio_label = lv_label_create(prog_hdr);
    lv_label_set_text(s_ratio_label, "0 / 0 项");
    lv_obj_set_style_text_font(s_ratio_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_ratio_label, UI_COLOR_TEXT_SUB, 0);

    s_progress_bar = lv_bar_create(dash);
    lv_obj_set_size(s_progress_bar, LV_PCT(100), 6);
    lv_bar_set_range(s_progress_bar, 0, 100);
    lv_bar_set_value(s_progress_bar, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_progress_bar, UI_COLOR_SURFACE_ALT, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_progress_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(s_progress_bar, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_progress_bar, UI_COLOR_PRIMARY, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_progress_bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(s_progress_bar, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);

    s_sub_stats = lv_label_create(dash);
    lv_label_set_text(s_sub_stats, "剩余待办 0 项");
    lv_obj_set_style_text_font(s_sub_stats, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_sub_stats, UI_COLOR_TEXT_MUTED, 0);

    /* Card 2: Next Up Focus Card */
    lv_obj_t *next = lv_obj_create(left);
    if (next == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(next);
    lv_obj_set_width(next, LV_PCT(100));
    lv_obj_set_flex_grow(next, 1);
    page_style_surface(next, UI_CARD_RADIUS);
    lv_obj_set_style_pad_hor(next, 16, 0);
    lv_obj_set_style_pad_ver(next, 12, 0);
    lv_obj_set_style_pad_row(next, 6, 0);
    lv_obj_set_flex_flow(next, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(next, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *next_hdr = lv_obj_create(next);
    lv_obj_remove_style_all(next_hdr);
    lv_obj_set_width(next_hdr, LV_PCT(100));
    lv_obj_set_height(next_hdr, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(next_hdr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(next_hdr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(next_hdr, 6, 0);
    lv_obj_remove_flag(next_hdr, LV_OBJ_FLAG_SCROLLABLE);

    s_next_dot = lv_obj_create(next_hdr);
    lv_obj_remove_style_all(s_next_dot);
    lv_obj_set_size(s_next_dot, 8, 8);
    lv_obj_set_style_radius(s_next_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_next_dot, UI_COLOR_SUCCESS, 0);
    lv_obj_set_style_bg_opa(s_next_dot, LV_OPA_COVER, 0);

    lv_obj_t *next_cap = lv_label_create(next_hdr);
    lv_label_set_text(next_cap, "NEXT UP");
    lv_obj_set_style_text_font(next_cap, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(next_cap, UI_COLOR_TEXT_MUTED, 0);

    s_next_meta = lv_label_create(next_hdr);
    lv_obj_set_flex_grow(s_next_meta, 1);
    lv_obj_set_style_text_align(s_next_meta, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_text(s_next_meta, "");
    lv_obj_set_style_text_font(s_next_meta, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_next_meta, UI_COLOR_TEXT_MUTED, 0);

    s_next_title = lv_label_create(next);
    lv_obj_set_width(s_next_title, LV_PCT(100));
    lv_obj_set_flex_grow(s_next_title, 1);
    lv_label_set_long_mode(s_next_title, LV_LABEL_LONG_MODE_DOTS);
    lv_label_set_text(s_next_title, "");
    lv_obj_set_style_text_font(s_next_title, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(s_next_title, UI_COLOR_TEXT, 0);

    lv_obj_t *focus_btn = lv_button_create(next);
    if (focus_btn != NULL) {
        lv_obj_set_width(focus_btn, LV_PCT(100));
        lv_obj_set_height(focus_btn, 40);
        page_style_button(focus_btn, UI_COLOR_PRIMARY, UI_COLOR_ON_PRIMARY, true);
        s_next_btn_label = lv_label_create(focus_btn);
        lv_label_set_text(s_next_btn_label, "开始专注");
        lv_obj_set_style_text_font(s_next_btn_label, ui_font(UI_FONT_SMALL), 0);
        lv_obj_set_style_text_color(s_next_btn_label, UI_COLOR_ON_PRIMARY, 0);
        lv_obj_center(s_next_btn_label);
        lv_obj_add_event_cb(focus_btn, next_focus_cb, LV_EVENT_CLICKED, NULL);
    }

    /* ==== Right Bento Card: Virtualized Todo List ==== */
    lv_obj_t *list_card = lv_obj_create(bento);
    if (list_card == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(list_card);
    lv_obj_set_flex_grow(list_card, 1);
    lv_obj_set_height(list_card, LV_PCT(100));
    page_style_surface(list_card, UI_CARD_RADIUS);
    lv_obj_set_style_pad_hor(list_card, 12, 0);
    lv_obj_set_style_pad_ver(list_card, 10, 0);
    lv_obj_set_style_pad_row(list_card, 8, 0);
    lv_obj_set_flex_flow(list_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(list_card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *list_hdr = lv_obj_create(list_card);
    lv_obj_remove_style_all(list_hdr);
    lv_obj_set_width(list_hdr, LV_PCT(100));
    lv_obj_set_height(list_hdr, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(list_hdr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(list_hdr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(list_hdr, 4, 0);
    lv_obj_remove_flag(list_hdr, LV_OBJ_FLAG_SCROLLABLE);

    s_list_heading = lv_label_create(list_hdr);
    lv_label_set_text(s_list_heading, s_filter_tabs[s_filter_index].heading);
    lv_obj_set_style_text_font(s_list_heading, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_list_heading, UI_COLOR_TEXT_SUB, 0);

    s_list_count = lv_label_create(list_hdr);
    lv_label_set_text(s_list_count, "0 项");
    lv_obj_set_style_text_font(s_list_count, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_list_count, UI_COLOR_TEXT_MUTED, 0);

    s_list = lv_obj_create(list_card);
    if (s_list == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(s_list);
    lv_obj_set_width(s_list, LV_PCT(100));
    lv_obj_set_flex_grow(s_list, 1);
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(s_list, TODO_ROW_GAP, 0);
    lv_obj_set_style_pad_right(s_list, 4, 0);
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);

    s_gap_top = gap_create();
    s_gap_bottom = gap_create();
    if (s_gap_top == NULL || s_gap_bottom == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_add_event_cb(s_list, list_scroll_cb, LV_EVENT_SCROLL, NULL);

    s_more = lv_label_create(list_card);
    if (s_more == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_set_width(s_more, LV_PCT(100));
    lv_label_set_text(s_more, "");
    lv_obj_set_style_text_font(s_more, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_more, UI_COLOR_TEXT_MUTED, 0);
    lv_obj_set_style_text_align(s_more, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_add_flag(s_more, LV_OBJ_FLAG_HIDDEN);

    (void)ui_event_bind(TODO_EVENT, TODO_EVENT_LIST_CHANGED, UI_PAGE_TODO, 0);
    SYS_LOGD(TAG, "todo Bento dashboard page built");
    return ESP_OK;
}

static void scroll_restore(void)
{
    if (s_list == NULL || s_scroll_y <= 0) {
        return;
    }
    if (lv_obj_get_scroll_y(s_list) == s_scroll_y) {
        return;
    }
    lv_obj_scroll_to_y(s_list, s_scroll_y, LV_ANIM_OFF);
    render_window(false);
}

static esp_err_t todo_on_show(void)
{
    s_dash_valid = false;
    clock_refresh(true);
    refresh();
    scroll_restore();
    return ESP_OK;
}

static esp_err_t todo_on_hide(void)
{
    if (s_list != NULL) {
        lv_anim_delete(s_list, NULL);
        s_scroll_y = lv_obj_get_scroll_y(s_list);
    }

    const size_t released = s_row_count;
    rows_clear();

    if (s_items != NULL) {
        todo_free_list(s_items);
        s_items = NULL;
        s_item_count = 0;
    }

    SYS_LOGD(TAG, "todo page hidden: %u row widgets released", (unsigned)released);
    return ESP_OK;
}

static esp_err_t todo_on_tick(void)
{
    clock_refresh(false);
    return ESP_OK;
}

static esp_err_t todo_on_event(int32_t event_id, void *data)
{
    (void)event_id;
    (void)data;
    refresh();
    return ESP_OK;
}

const ui_page_t page_todo = {
    .id = UI_PAGE_TODO,
    .name = "todo",
    .create = todo_create,
    .on_show = todo_on_show,
    .on_hide = todo_on_hide,
    .on_tick = todo_on_tick,
    .tick_period_ms = 1000,
    .on_event = todo_on_event,
};

/* ------------------------------------------------------------------------ */
/* Detail page (FR2 / UI_PAGE_TODO_DETAIL)                                   */
/* ------------------------------------------------------------------------ */

static uint32_t s_detail_id;
static lv_obj_t *s_detail_body;
static lv_obj_t *s_detail_title;
static lv_obj_t *s_detail_meta;
static lv_obj_t *s_detail_desc;

void page_todo_detail_set_id(uint32_t id)
{
    s_detail_id = id;
}

static void detail_set_text(lv_obj_t *label, const char *text)
{
    if (label == NULL) {
        return;
    }
    if (strcmp(lv_label_get_text(label), text) == 0) {
        return;
    }
    lv_label_set_text(label, text);
}

static void due_text_format(int64_t due_ts, char *out, size_t out_len)
{
    if (due_ts <= 0) {
        strlcpy(out, "无到期时间", out_len);
        return;
    }
    if (!sys_time_synced()) {
        strlcpy(out, "未校时", out_len);
        return;
    }

    const time_t due = (time_t)due_ts;
    struct tm tm_due;
    if (localtime_r(&due, &tm_due) == NULL) {
        strlcpy(out, "未校时", out_len);
        return;
    }
    int year = tm_due.tm_year + 1900;
    int mon = tm_due.tm_mon + 1;
    int day = tm_due.tm_mday;
    int hour = tm_due.tm_hour;
    int min = tm_due.tm_min;
    if (year < 1970) year = 1970;
    if (year > 9999) year = 9999;
    if (mon < 1) mon = 1;
    if (mon > 12) mon = 12;
    if (day < 1) day = 1;
    if (day > 31) day = 31;
    if (hour < 0) hour = 0;
    if (hour > 23) hour = 23;
    if (min < 0) min = 0;
    if (min > 59) min = 59;
    char tmp[24];
    snprintf(tmp, sizeof(tmp), "%04d-%02d-%02d %02d:%02d", year, mon, day, hour, min);
    strlcpy(out, tmp, out_len);
}

static void detail_refresh(void)
{
    if (s_detail_title == NULL) {
        return;
    }

    todo_item_t item;
    if (todo_get(s_detail_id, &item) != ESP_OK) {
        detail_set_text(s_detail_title, "该待办已不存在");
        detail_set_text(s_detail_meta, "");
        detail_set_text(s_detail_desc, "");
        return;
    }

    detail_set_text(s_detail_title, item.title);
    detail_set_text(s_detail_desc, item.desc[0] != '\0' ? item.desc : "（无备注）");

    static const char *const sync_names[] = { "未同步", "待同步", "已同步", "同步失败" };
    const char *sync = (item.sync_state < 4) ? sync_names[item.sync_state] : "?";

    char due[32];
    due_text_format(item.due_ts, due, sizeof(due));

    const char *rep = "";
    if (item.repeat == TODO_REPEAT_DAILY) {
        rep = " · 每日重复";
    } else if (item.repeat == TODO_REPEAT_WEEKDAYS) {
        rep = " · 工作日重复";
    } else if (item.repeat == TODO_REPEAT_WEEKLY) {
        rep = " · 每周重复";
    }

    char meta[192];
    snprintf(meta, sizeof(meta), "#%lu · %s · 优先级%s%s · %s · 到期 %s",
             (unsigned long)item.id, item.done ? "已完成" : "未完成",
             priority_name(item.priority), rep, sync, due);
    detail_set_text(s_detail_meta, meta);
}

static void detail_focus_cb(lv_event_t *e)
{
    (void)e;
    todo_item_t item;
    if (todo_get(s_detail_id, &item) != ESP_OK) {
        return;
    }
    (void)focus_start(0, FOCUS_PHASE_WORK, item.id, item.title);
    (void)ui_nav_push(UI_PAGE_FOCUS);
}

static void detail_delete_confirm_cb(lv_event_t *e)
{
    lv_obj_t *mbox = (lv_obj_t *)lv_event_get_user_data(e);
    if (mbox == NULL) {
        return;
    }
    const uint32_t id = (uint32_t)(uintptr_t)lv_obj_get_user_data(mbox);

    const esp_err_t err = todo_delete(id);
    if (err == ESP_OK) {
        ui_toast("已删除");
    } else {
        ui_toast("删除失败：%s", esp_err_to_name(err));
    }

    lv_msgbox_close(mbox);
    if (err == ESP_OK) {
        (void)ui_nav_back();
    }
}

static void detail_delete_cb(lv_event_t *e)
{
    (void)e;
    if (s_detail_id == 0) {
        return;
    }
    char text[256];
    todo_item_t item;
    if (todo_get(s_detail_id, &item) == ESP_OK) {
        const int n = snprintf(text, sizeof(text), "确认删除「%s」？删除后无法恢复。", item.title);
        if (n < 0 || (size_t)n >= sizeof(text)) {
            strlcpy(text, "确认删除这条待办？删除后无法恢复。", sizeof(text));
        }
    } else {
        strlcpy(text, "确认删除这条待办？删除后无法恢复。", sizeof(text));
    }

    lv_obj_t *mbox = ui_dialog_confirm("删除待办", text, "删除", "取消",
                                       detail_delete_confirm_cb, (void *)(uintptr_t)s_detail_id);
    if (mbox == NULL) {
        ui_toast("无法打开确认框");
    }
}

static void detail_content_build(void)
{
    if (s_detail_body == NULL || s_detail_title != NULL) {
        return;
    }

    s_detail_title = lv_label_create(s_detail_body);
    if (s_detail_title == NULL) {
        return;
    }
    lv_obj_set_width(s_detail_title, LV_PCT(100));
    lv_label_set_long_mode(s_detail_title, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(s_detail_title, ui_font(UI_FONT_TITLE), 0);
    lv_obj_set_style_text_color(s_detail_title, UI_COLOR_TEXT, 0);

    s_detail_meta = lv_label_create(s_detail_body);
    if (s_detail_meta == NULL) {
        return;
    }
    lv_obj_set_width(s_detail_meta, LV_PCT(100));
    lv_label_set_long_mode(s_detail_meta, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(s_detail_meta, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_detail_meta, UI_COLOR_TEXT_MUTED, 0);

    s_detail_desc = lv_label_create(s_detail_body);
    if (s_detail_desc == NULL) {
        return;
    }
    lv_obj_set_width(s_detail_desc, LV_PCT(100));
    lv_label_set_long_mode(s_detail_desc, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(s_detail_desc, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(s_detail_desc, UI_COLOR_TEXT, 0);
}

static void detail_content_clear(void)
{
    if (s_detail_title != NULL) {
        lv_obj_delete(s_detail_title);
        s_detail_title = NULL;
    }
    if (s_detail_meta != NULL) {
        lv_obj_delete(s_detail_meta);
        s_detail_meta = NULL;
    }
    if (s_detail_desc != NULL) {
        lv_obj_delete(s_detail_desc);
        s_detail_desc = NULL;
    }
}

static esp_err_t todo_detail_create(lv_obj_t *parent)
{
    (void)page_header_create(parent, "待办详情");

    if (ui_card_create(parent, NULL, &s_detail_body) == NULL) {
        return ESP_ERR_NO_MEM;
    }

    lv_obj_t *act_row = lv_obj_create(parent);
    if (act_row != NULL) {
        lv_obj_remove_style_all(act_row);
        lv_obj_set_width(act_row, LV_PCT(100));
        lv_obj_set_height(act_row, UI_TOUCH_MIN);
        lv_obj_set_flex_flow(act_row, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(act_row, 10, 0);
        lv_obj_remove_flag(act_row, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *focus_btn = lv_button_create(act_row);
        if (focus_btn != NULL) {
            lv_obj_set_flex_grow(focus_btn, 1);
            lv_obj_set_height(focus_btn, UI_TOUCH_MIN);
            page_style_button(focus_btn, UI_COLOR_PRIMARY, UI_COLOR_ON_PRIMARY, true);
            lv_obj_t *fl = lv_label_create(focus_btn);
            lv_label_set_text(fl, "对此待办开启番茄专注");
            lv_obj_set_style_text_font(fl, ui_font(UI_FONT_BODY), 0);
            lv_obj_set_style_text_color(fl, UI_COLOR_ON_PRIMARY, 0);
            lv_obj_center(fl);
            lv_obj_add_event_cb(focus_btn, detail_focus_cb, LV_EVENT_CLICKED, NULL);
        }

        lv_obj_t *del_btn = lv_button_create(act_row);
        if (del_btn != NULL) {
            lv_obj_set_width(del_btn, 104);
            lv_obj_set_height(del_btn, UI_TOUCH_MIN);
            page_style_button(del_btn, UI_COLOR_DANGER, UI_COLOR_DANGER, true);
            lv_obj_t *dl = lv_label_create(del_btn);
            lv_label_set_text(dl, "删除");
            lv_obj_set_style_text_font(dl, ui_font(UI_FONT_BODY), 0);
            lv_obj_set_style_text_color(dl, UI_COLOR_DANGER, 0);
            lv_obj_center(dl);
            lv_obj_add_event_cb(del_btn, detail_delete_cb, LV_EVENT_CLICKED, NULL);
        }
    }

    (void)ui_event_bind(TODO_EVENT, TODO_EVENT_LIST_CHANGED, UI_PAGE_TODO_DETAIL, 0);
    return ESP_OK;
}

static esp_err_t todo_detail_on_show(void)
{
    detail_content_build();
    detail_refresh();
    return ESP_OK;
}

static esp_err_t todo_detail_on_hide(void)
{
    detail_content_clear();
    return ESP_OK;
}

static esp_err_t todo_detail_on_event(int32_t event_id, void *data)
{
    (void)event_id;
    (void)data;
    detail_refresh();
    return ESP_OK;
}

const ui_page_t page_todo_detail = {
    .id = UI_PAGE_TODO_DETAIL,
    .name = "todo_detail",
    .create = todo_detail_create,
    .on_show = todo_detail_on_show,
    .on_hide = todo_detail_on_hide,
    .on_event = todo_detail_on_event,
};
