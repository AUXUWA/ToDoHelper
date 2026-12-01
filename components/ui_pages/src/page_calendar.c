/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file page_calendar.c
 * @brief Editorial 2-column Bento calendar & schedule page for 800x480 screen.
 *
 * Layout (zero-scroll 772x408 usable canvas):
 *   - Left Bento Card (~472 px wide, full height):
 *       Top Month Bar: [Back] [<]  2026 年 12 月  [>]
 *       Month Grid   : 7 columns x 5-6 generous rows (~48-56 px tall per cell)
 *                      with high-contrast selected pill, today ring, and due dots.
 *   - Right Bento Column (288 px wide, full height):
 *       Top Clock Card : Giant HH:MM, date + weekday, monthly due count pill,
 *                        and compact [今天] / [校时] pills.
 *       Bottom Agenda  : Selected day's schedule (up to 5 due todos).
 *
 * All performance invariants are preserved: single todo snapshot per repaint,
 * per-cell dirty checking, 1 Hz clock diffing, event gating, and on_hide RAM
 * reclaim of the grid + agenda content.
 */

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "calendar_service.h"
#include "pages_internal.h"
#include "todo_manager.h"

static const char *TAG = "page_calendar";

#define CAL_MAX_DAYS 31
#define CAL_COLS 7
#define CAL_MAX_MARKS 32
#define CAL_DETAIL_MAX_LINES 5
#define CAL_TIME_UNSYNCED "--:--"

/* ---- Shell containers (built once) -------------------------------------- */
static lv_obj_t *s_parent;
static lv_obj_t *s_left_card;
static lv_obj_t *s_right_col;

static lv_obj_t *s_clock;
static lv_obj_t *s_date_line;
static lv_obj_t *s_month_due_lbl;
static lv_obj_t *s_month_title;

/* ---- Dynamic content (destroyed on_hide, rebuilt on_show) --------------- */
static lv_obj_t *s_grid;
static lv_obj_t *s_detail;
static lv_obj_t *s_detail_title;
static lv_obj_t *s_detail_badge;
static lv_obj_t *s_detail_list;
static lv_obj_t *s_detail_hint;
static lv_obj_t *s_detail_rows[CAL_DETAIL_MAX_LINES];

static int s_week_rows;

typedef enum {
    CAL_FILL_PLAIN = 0,
    CAL_FILL_TODAY,
    CAL_FILL_SELECTED,
    CAL_FILL_TODAY_SELECTED,
} cal_fill_t;

typedef enum {
    CAL_DOT_NONE = 0,
    CAL_DOT_OPEN,
    CAL_DOT_DONE,
} cal_dot_t;

#define CAL_PAINT_UNSET 0xFF

typedef struct {
    lv_obj_t *btn;
    lv_obj_t *label;
    lv_obj_t *dot;
    uint8_t fill;
    uint8_t dot_kind;
} cal_cell_t;

static cal_cell_t s_cells[CAL_MAX_DAYS];

static int s_year = 2026;
static int s_month = 1;
static int s_selected_day;
static bool s_have_date;

static bool s_clock_valid;
static int s_last_min = -1;
static int s_last_hour = -1;
static int s_last_mday = -1;
static int s_last_mon = -1;
static int s_last_year = -1;

static uint16_t s_month_due;
static bool s_month_due_painted;
static uint16_t s_painted_month_due;

static const char *const s_week_names[] = { "日", "一", "二", "三", "四", "五", "六" };

/* ------------------------------------------------------------------------ */
/* One snapshot of the todo list per repaint                                 */
/* ------------------------------------------------------------------------ */

typedef struct {
    const todo_item_t *items;
    size_t count;
    uint32_t version;
    bool ok;
} cal_snap_t;

static void snap_take(cal_snap_t *snap)
{
    snap->version = todo_version();
    snap->items = NULL;
    snap->count = 0;
    snap->ok = false;

    todo_item_t *items = NULL;
    size_t count = 0;
    if (todo_list(&items, &count) != ESP_OK) {
        return;
    }
    snap->items = items;
    snap->count = count;
    snap->ok = true;
}

static void snap_release(cal_snap_t *snap)
{
    if (snap->items != NULL) {
        todo_free_list((todo_item_t *)snap->items);
    }
    snap->items = NULL;
    snap->count = 0;
}

static struct {
    bool valid;
    uint32_t version;
    int year;
    int month;
    int selected;
    int today;
    bool synced;
} s_paint;

static void refresh_clock(void);
static void render_grid(const cal_snap_t *snap);
static void render_detail(const cal_snap_t *snap);
static void refresh_page(const cal_snap_t *snap);
static void repaint_page(void);
static void repaint_grid(void);

/* ------------------------------------------------------------------------ */
/* Clock helper                                                              */
/* ------------------------------------------------------------------------ */

typedef struct {
    bool valid;
    int year;
    int month;
    int day;
    int today;
} cal_now_t;

static cal_now_t read_now(void)
{
    cal_now_t n = { .valid = false, .year = 0, .month = 0, .day = 0, .today = -1 };

    struct tm now = { 0 };
    if (!s_have_date || calendar_get_now(&now) != ESP_OK) {
        return n;
    }
    n.valid = true;
    n.year = now.tm_year + 1900;
    n.month = now.tm_mon + 1;
    n.day = now.tm_mday;
    if (n.year == s_year && n.month == s_month) {
        n.today = n.day;
    }
    return n;
}

/* ------------------------------------------------------------------------ */
/* Due-date marks                                                            */
/* ------------------------------------------------------------------------ */

typedef struct {
    uint16_t open;
    uint16_t done;
} cal_mark_t;

static cal_mark_t s_marks[CAL_MAX_MARKS];

static bool s_marks_valid;
static uint32_t s_marks_version;
static int s_marks_year;
static int s_marks_month;
static bool s_marks_synced;
static int s_marks_now_year;
static int s_marks_now_month;

static bool due_date(const todo_item_t *it, int *year, int *month, int *day)
{
    if (it->due_ts <= 0) {
        return false;
    }
    const time_t due = (time_t)it->due_ts;
    struct tm tm_due;
    if (localtime_r(&due, &tm_due) == NULL) {
        return false;
    }
    *year = tm_due.tm_year + 1900;
    *month = tm_due.tm_mon + 1;
    *day = tm_due.tm_mday;
    return true;
}

static void collect_marks(const cal_snap_t *snap, const cal_now_t *now)
{
    memset(s_marks, 0, sizeof(s_marks));
    s_month_due = 0;

    for (size_t i = 0; i < snap->count; i++) {
        const todo_item_t *it = &snap->items[i];
        int year = 0;
        int month = 0;
        int day = 0;
        if (!due_date(it, &year, &month, &day)) {
            continue;
        }

        if (now->valid && !it->done && year == now->year && month == now->month) {
            s_month_due++;
        }

        if (year != s_year || month != s_month) {
            continue;
        }
        if (day < 1 || day > CAL_MAX_MARKS) {
            continue;
        }

        if (it->done) {
            s_marks[day - 1].done++;
        } else {
            s_marks[day - 1].open++;
        }
    }
}

static void paint_month_count(void)
{
    if (s_month_due_lbl == NULL) {
        return;
    }
    if (s_month_due_painted && s_month_due == s_painted_month_due) {
        return;
    }
    s_month_due_painted = true;
    s_painted_month_due = s_month_due;

    if (s_month_due == 0) {
        lv_label_set_text(s_month_due_lbl, "本月无到期");
        lv_obj_set_style_text_color(s_month_due_lbl, UI_COLOR_TEXT_MUTED, 0);
    } else {
        lv_label_set_text_fmt(s_month_due_lbl, "本月 %u 项待办", (unsigned)s_month_due);
        lv_obj_set_style_text_color(s_month_due_lbl, UI_COLOR_WARNING, 0);
    }
}

/* ------------------------------------------------------------------------ */
/* Grid                                                                      */
/* ------------------------------------------------------------------------ */

typedef struct {
    bool valid;
    int year;
    int month;
} cal_grid_paint_t;

static cal_grid_paint_t s_grid_paint;

static void day_clicked_cb(lv_event_t *e)
{
    const int day = (int)(intptr_t)lv_event_get_user_data(e);
    if (day < 1) {
        return;
    }
    s_selected_day = (s_selected_day == day) ? 0 : day;
    repaint_page();
}

static const int32_t *cal_grid_rows(int week_rows)
{
    if (week_rows < 1 || week_rows > 6) {
        week_rows = 6;
    }
    static int32_t rows[8];
    rows[0] = LV_GRID_CONTENT;
    for (int i = 0; i < 6; i++) {
        rows[1 + i] = (i < week_rows) ? LV_GRID_FR(1) : LV_GRID_CONTENT;
    }
    rows[7] = LV_GRID_TEMPLATE_LAST;
    return rows;
}

static void render_grid(const cal_snap_t *snap)
{
    if (s_grid == NULL) {
        return;
    }

    struct tm days[CAL_MAX_DAYS];
    size_t count = 0;
    if (calendar_get_month(s_year, s_month, days, &count) != ESP_OK) {
        return;
    }

    const cal_now_t now = read_now();

    if (s_selected_day > (int)count) {
        s_selected_day = 0;
    }

    if (s_have_date) {
        if (!s_marks_valid || snap->version != s_marks_version ||
            s_year != s_marks_year || s_month != s_marks_month ||
            now.valid != s_marks_synced || now.year != s_marks_now_year ||
            now.month != s_marks_now_month) {
            collect_marks(snap, &now);
            s_marks_valid = snap->ok;
            s_marks_version = snap->version;
            s_marks_year = s_year;
            s_marks_month = s_month;
            s_marks_synced = now.valid;
            s_marks_now_year = now.year;
            s_marks_now_month = now.month;
        }
        paint_month_count();
    } else {
        memset(s_marks, 0, sizeof(s_marks));
        s_marks_valid = false;
    }

    const int first_wday = (count > 0) ? days[0].tm_wday : 0;
    const int week_rows = (int)((first_wday + (int)count + CAL_COLS - 1) / CAL_COLS);
    s_week_rows = week_rows;

    const bool geom = !s_grid_paint.valid || s_grid_paint.year != s_year ||
                      s_grid_paint.month != s_month;
    if (geom) {
        if (s_month_title != NULL) {
            lv_label_set_text_fmt(s_month_title, "%04d 年 %02d 月", s_year, s_month);
        }

        static const int32_t cols[] = { LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1),
                                        LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1),
                                        LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST };
        lv_obj_set_grid_dsc_array(s_grid, cols, cal_grid_rows(week_rows));

        for (int i = (int)count; i < CAL_MAX_DAYS; i++) {
            if (s_cells[i].btn != NULL) {
                lv_obj_add_flag(s_cells[i].btn, LV_OBJ_FLAG_HIDDEN);
            }
        }

        s_grid_paint.valid = true;
        s_grid_paint.year = s_year;
        s_grid_paint.month = s_month;
    }

    for (size_t i = 0; i < count; i++) {
        cal_cell_t *cell = &s_cells[i];
        if (cell->btn == NULL || cell->label == NULL) {
            continue;
        }

        const int day = days[i].tm_mday;
        if (geom) {
            const int pos = first_wday + (int)i;
            lv_obj_set_grid_cell(cell->btn, LV_GRID_ALIGN_STRETCH, pos % CAL_COLS, 1,
                                 LV_GRID_ALIGN_STRETCH, pos / CAL_COLS + 1, 1);
            lv_label_set_text_fmt(cell->label, "%d", day);
            lv_obj_remove_flag(cell->btn, LV_OBJ_FLAG_HIDDEN);
        }

        const bool is_today = (day == now.today);
        const bool is_selected = (day == s_selected_day);

        cal_fill_t fill;
        if (is_selected) {
            fill = is_today ? CAL_FILL_TODAY_SELECTED : CAL_FILL_SELECTED;
        } else if (is_today) {
            fill = CAL_FILL_TODAY;
        } else {
            fill = CAL_FILL_PLAIN;
        }
        if (cell->fill != (uint8_t)fill) {
            cell->fill = (uint8_t)fill;
            switch (fill) {
            case CAL_FILL_SELECTED:
                lv_obj_set_style_bg_opa(cell->btn, LV_OPA_COVER, 0);
                lv_obj_set_style_bg_color(cell->btn, UI_COLOR_PRIMARY, 0);
                lv_obj_set_style_text_color(cell->label, UI_COLOR_ON_PRIMARY, 0);
                lv_obj_set_style_border_width(cell->btn, 0, 0);
                break;
            case CAL_FILL_TODAY_SELECTED:
                lv_obj_set_style_bg_opa(cell->btn, LV_OPA_COVER, 0);
                lv_obj_set_style_bg_color(cell->btn, UI_COLOR_PRIMARY, 0);
                lv_obj_set_style_text_color(cell->label, UI_COLOR_ON_PRIMARY, 0);
                lv_obj_set_style_border_width(cell->btn, 2, 0);
                lv_obj_set_style_border_color(cell->btn, UI_COLOR_ACCENT, 0);
                break;
            case CAL_FILL_TODAY:
                lv_obj_set_style_bg_opa(cell->btn, LV_OPA_COVER, 0);
                lv_obj_set_style_bg_color(cell->btn, UI_COLOR_SURFACE_ALT, 0);
                lv_obj_set_style_border_width(cell->btn, 1, 0);
                lv_obj_set_style_border_color(cell->btn, UI_COLOR_ACCENT, 0);
                lv_obj_set_style_text_color(cell->label, UI_COLOR_TEXT, 0);
                break;
            case CAL_FILL_PLAIN:
            default:
                lv_obj_set_style_bg_opa(cell->btn, LV_OPA_TRANSP, 0);
                lv_obj_set_style_text_color(cell->label, UI_COLOR_TEXT, 0);
                lv_obj_set_style_border_width(cell->btn, 0, 0);
                break;
            }
        }

        if (cell->dot != NULL) {
            const cal_mark_t *mark =
                &s_marks[(day >= 1 && day <= CAL_MAX_MARKS) ? day - 1 : 0];
            cal_dot_t dot = CAL_DOT_NONE;
            if (mark->open > 0) {
                dot = CAL_DOT_OPEN;
            } else if (mark->done > 0) {
                dot = CAL_DOT_DONE;
            }

            if (cell->dot_kind != (uint8_t)dot) {
                cell->dot_kind = (uint8_t)dot;
                if (dot == CAL_DOT_OPEN) {
                    lv_obj_set_style_bg_color(cell->dot, UI_COLOR_WARNING, 0);
                    lv_obj_set_style_bg_opa(cell->dot, LV_OPA_COVER, 0);
                    lv_obj_remove_flag(cell->dot, LV_OBJ_FLAG_HIDDEN);
                } else if (dot == CAL_DOT_DONE) {
                    lv_obj_set_style_bg_color(cell->dot, UI_COLOR_SUCCESS, 0);
                    lv_obj_set_style_bg_opa(cell->dot, LV_OPA_COVER, 0);
                    lv_obj_remove_flag(cell->dot, LV_OBJ_FLAG_HIDDEN);
                } else {
                    lv_obj_add_flag(cell->dot, LV_OBJ_FLAG_HIDDEN);
                }
            }
        }
    }
}

/* ------------------------------------------------------------------------ */
/* Selected-day agenda panel (right bottom card)                             */
/* ------------------------------------------------------------------------ */

static void detail_row_paint(int idx, const char *text, lv_color_t color)
{
    if (idx < 0 || idx >= CAL_DETAIL_MAX_LINES) {
        return;
    }
    lv_obj_t *row = s_detail_rows[idx];
    if (row == NULL) {
        return;
    }
    const char *cur = lv_label_get_text(row);
    if (cur == NULL || strcmp(cur, text) != 0) {
        lv_label_set_text(row, text);
    }
    lv_obj_set_style_text_color(row, color, 0);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_HIDDEN);
}

static void render_detail(const cal_snap_t *snap)
{
    if (s_detail == NULL || s_detail_title == NULL || s_detail_list == NULL ||
        s_detail_hint == NULL) {
        return;
    }

    int target_day = s_selected_day;
    if (target_day < 1) {
        const cal_now_t now = read_now();
        if (now.today > 0) {
            target_day = now.today;
        }
    }

    if (target_day < 1) {
        lv_label_set_text(s_detail_title, "当日日程");
        if (s_detail_badge != NULL) {
            lv_label_set_text(s_detail_badge, "--");
        }
        lv_obj_add_flag(s_detail_list, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_detail_hint, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(s_detail_hint, "点按左侧日期查看当天到期待办");
        return;
    }

    struct tm sel = { 0 };
    sel.tm_year = s_year - 1900;
    sel.tm_mon = s_month - 1;
    sel.tm_mday = target_day;
    sel.tm_hour = 12;
    sel.tm_isdst = -1;
    const char *wd = "?";
    if (mktime(&sel) != (time_t)-1 && sel.tm_wday >= 0 && sel.tm_wday < 7) {
        wd = s_week_names[sel.tm_wday];
    }

    const todo_item_t *first[CAL_DETAIL_MAX_LINES] = { NULL };
    size_t total = 0;
    for (size_t i = 0; i < snap->count; i++) {
        const todo_item_t *it = &snap->items[i];
        int year = 0;
        int month = 0;
        int day = 0;
        if (!due_date(it, &year, &month, &day)) {
            continue;
        }
        if (year != s_year || month != s_month || day != target_day) {
            continue;
        }
        if (total < CAL_DETAIL_MAX_LINES) {
            first[total] = it;
        }
        total++;
    }

    lv_label_set_text_fmt(s_detail_title, "%d月%d日 · 周%s", s_month, target_day, wd);
    if (s_detail_badge != NULL) {
        lv_label_set_text_fmt(s_detail_badge, "%u 项", (unsigned)total);
        lv_obj_set_style_text_color(s_detail_badge,
                                    total > 0 ? UI_COLOR_ACCENT : UI_COLOR_TEXT_MUTED, 0);
    }

    if (total == 0) {
        lv_obj_add_flag(s_detail_list, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_detail_hint, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(s_detail_hint, "当日无到期待办，享受轻松时光");
        return;
    }

    lv_obj_add_flag(s_detail_hint, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_detail_list, LV_OBJ_FLAG_HIDDEN);

    const size_t body = (total > CAL_DETAIL_MAX_LINES) ? (CAL_DETAIL_MAX_LINES - 1) : total;
    char line[TODO_TITLE_MAX + 16];
    size_t used = 0;
    for (size_t i = 0; i < body; i++) {
        if (first[i]->done) {
            snprintf(line, sizeof(line), "✓ %s", first[i]->title);
            detail_row_paint((int)used, line, UI_COLOR_TEXT_MUTED);
        } else {
            snprintf(line, sizeof(line), "• %s", first[i]->title);
            detail_row_paint((int)used, line, UI_COLOR_TEXT);
        }
        used++;
    }

    if (total > body) {
        snprintf(line, sizeof(line), "还有 %u 项待办…", (unsigned)(total - body));
        detail_row_paint((int)used, line, UI_COLOR_TEXT_SUB);
        used++;
    }

    for (size_t i = used; i < CAL_DETAIL_MAX_LINES; i++) {
        if (s_detail_rows[i] != NULL) {
            lv_obj_add_flag(s_detail_rows[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
}

/* ------------------------------------------------------------------------ */
/* Repaint coordination                                                      */
/* ------------------------------------------------------------------------ */

static void refresh_page(const cal_snap_t *snap)
{
    render_grid(snap);
    render_detail(snap);

    s_paint.valid = snap->ok;
    if (snap->ok) {
        s_paint.version = snap->version;
        s_paint.year = s_year;
        s_paint.month = s_month;
        s_paint.selected = s_selected_day;
        s_paint.today = read_now().today;
        s_paint.synced = s_have_date;
    }
}

static void repaint_page(void)
{
    cal_snap_t snap;
    snap_take(&snap);
    refresh_page(&snap);
    snap_release(&snap);
}

static void repaint_grid(void)
{
    if (s_grid == NULL) {
        return;
    }
    cal_snap_t snap;
    snap_take(&snap);
    render_grid(&snap);
    render_detail(&snap);
    snap_release(&snap);
}

static bool page_paint_stale(void)
{
    if (!s_paint.valid) return true;
    if (todo_version() != s_paint.version) return true;
    if (s_have_date != s_paint.synced) return true;
    if (s_year != s_paint.year || s_month != s_paint.month) return true;
    if (s_selected_day != s_paint.selected) return true;
    return read_now().today != s_paint.today;
}

/* ------------------------------------------------------------------------ */
/* Navigation & Sync callbacks                                               */
/* ------------------------------------------------------------------------ */

static void shift_month(int delta)
{
    s_month += delta;
    while (s_month < 1) {
        s_month += 12;
        s_year--;
    }
    while (s_month > 12) {
        s_month -= 12;
        s_year++;
    }
    s_selected_day = 0;
    repaint_page();
}

static void prev_clicked_cb(lv_event_t *e)
{
    (void)e;
    shift_month(-1);
}

static void next_clicked_cb(lv_event_t *e)
{
    (void)e;
    shift_month(1);
}

static void today_clicked_cb(lv_event_t *e)
{
    (void)e;
    struct tm now;
    if (calendar_get_now(&now) != ESP_OK) {
        ui_toast("时间未同步，请先联网校时");
        return;
    }
    s_year = now.tm_year + 1900;
    s_month = now.tm_mon + 1;
    s_selected_day = now.tm_mday;
    repaint_page();
}

static void refresh_clicked_cb(lv_event_t *e)
{
    (void)e;
    const esp_err_t err = calendar_sync_ntp_async();
    if (err == ESP_ERR_TIMEOUT) {
        ui_toast("正在校时，请稍候…");
    } else if (err != ESP_OK) {
        ui_toast("校时失败：%s", esp_err_to_name(err));
    } else {
        ui_toast("正在校时…");
    }
}

static esp_err_t calendar_on_sync_result(int32_t event_id, void *data)
{
    (void)event_id;
    const esp_err_t err = (data != NULL) ? *(const esp_err_t *)data : ESP_FAIL;
    ui_toast(err == ESP_OK ? "校时成功" : "校时失败：%s", esp_err_to_name(err));
    if (err == ESP_OK) {
        refresh_clock();
    }
    return ESP_OK;
}

/* ------------------------------------------------------------------------ */
/* 1 Hz Clock update (diffed)                                                */
/* ------------------------------------------------------------------------ */

static void refresh_clock(void)
{
    if (s_clock == NULL || s_date_line == NULL) {
        return;
    }

    const bool synced = calendar_time_synced();
    if (!synced) {
        if (s_clock_valid) {
            s_clock_valid = false;
            lv_label_set_text(s_clock, CAL_TIME_UNSYNCED);
            lv_obj_set_style_text_color(s_clock, UI_COLOR_TEXT_MUTED, 0);
            lv_label_set_text(s_date_line, "时间未同步");
            if (s_month_due_lbl != NULL) {
                lv_label_set_text(s_month_due_lbl, "等待校时");
                lv_obj_set_style_text_color(s_month_due_lbl, UI_COLOR_TEXT_MUTED, 0);
            }
            s_month_due_painted = false;
        }
        if (s_have_date) {
            s_have_date = false;
            repaint_grid();
        }
        return;
    }

    struct tm now = { 0 };
    if (calendar_get_now(&now) != ESP_OK) {
        return;
    }

    const bool was_valid = s_clock_valid;
    const bool time_changed = (now.tm_hour != s_last_hour) || (now.tm_min != s_last_min);
    const bool date_changed = (now.tm_mday != s_last_mday) || (now.tm_mon != s_last_mon) ||
                              (now.tm_year != s_last_year);

    if (!was_valid || time_changed) {
        lv_label_set_text_fmt(s_clock, "%02d:%02d", now.tm_hour, now.tm_min);
        s_last_hour = now.tm_hour;
        s_last_min = now.tm_min;
        if (!was_valid) {
            lv_obj_set_style_text_color(s_clock, UI_COLOR_TEXT, 0);
        }
    }

    if (!was_valid || date_changed) {
        const char *wd = (now.tm_wday >= 0 && now.tm_wday < 7) ? s_week_names[now.tm_wday] : "?";
        lv_label_set_text_fmt(s_date_line, "%d 月 %d 日 · 星期%s",
                              now.tm_mon + 1, now.tm_mday, wd);
        s_last_mday = now.tm_mday;
        s_last_mon = now.tm_mon;
        s_last_year = now.tm_year;
    }

    if (!s_clock_valid) {
        s_clock_valid = true;
    }

    if (!s_have_date) {
        s_have_date = true;
        s_year = now.tm_year + 1900;
        s_month = now.tm_mon + 1;
        repaint_grid();
    } else if (date_changed) {
        repaint_grid();
    }
}

/* ------------------------------------------------------------------------ */
/* Button helpers                                                            */
/* ------------------------------------------------------------------------ */

static lv_obj_t *pill_btn_create(lv_obj_t *parent, const char *text,
                                 lv_color_t bg, lv_color_t fg, lv_event_cb_t cb)
{
    lv_obj_t *btn = lv_button_create(parent);
    if (btn == NULL) {
        return NULL;
    }
    lv_obj_set_height(btn, UI_TOUCH_MIN);
    lv_obj_set_flex_grow(btn, 1);
    page_style_button(btn, bg, fg, true);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_font(lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(lbl, fg, 0);
    lv_obj_center(lbl);

    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, NULL);
    return btn;
}

/* ------------------------------------------------------------------------ */
/* Dynamic content (grid + agenda panel)                                     */
/* ------------------------------------------------------------------------ */

static void content_destroy(void)
{
    if (s_grid != NULL) {
        lv_obj_delete(s_grid);
        s_grid = NULL;
    }
    memset(s_cells, 0, sizeof(s_cells));
    memset(&s_grid_paint, 0, sizeof(s_grid_paint));
    s_paint.valid = false;

    if (s_detail != NULL) {
        lv_obj_delete(s_detail);
        s_detail = NULL;
    }
    s_detail_title = NULL;
    s_detail_badge = NULL;
    s_detail_list = NULL;
    s_detail_hint = NULL;
    memset(s_detail_rows, 0, sizeof(s_detail_rows));
}

static bool content_create(void)
{
    if (s_left_card == NULL || s_right_col == NULL) {
        return false;
    }
    if (s_grid != NULL) {
        return true;
    }

    /* ---- Month Grid inside Left Bento Card ---- */
    s_grid = lv_obj_create(s_left_card);
    if (s_grid == NULL) {
        return false;
    }
    lv_obj_remove_style_all(s_grid);
    lv_obj_set_width(s_grid, LV_PCT(100));
    lv_obj_set_flex_grow(s_grid, 1);
    lv_obj_set_style_pad_top(s_grid, 6, 0);
    lv_obj_set_style_pad_row(s_grid, 4, 0);
    lv_obj_set_style_pad_column(s_grid, 5, 0);
    lv_obj_remove_flag(s_grid, LV_OBJ_FLAG_SCROLLABLE);

    static const int32_t cols[] = { LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1),
                                    LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1),
                                    LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST };
    lv_obj_set_grid_dsc_array(s_grid, cols, cal_grid_rows(s_week_rows));

    for (int i = 0; i < CAL_COLS; i++) {
        lv_obj_t *head = lv_label_create(s_grid);
        if (head == NULL) {
            content_destroy();
            return false;
        }
        lv_label_set_text(head, s_week_names[i]);
        lv_obj_set_style_text_font(head, ui_font(UI_FONT_SMALL), 0);
        const bool weekend = (i == 0 || i == 6);
        lv_obj_set_style_text_color(head, weekend ? UI_COLOR_WARNING : UI_COLOR_TEXT_MUTED, 0);
        lv_obj_set_grid_cell(head, LV_GRID_ALIGN_CENTER, i, 1, LV_GRID_ALIGN_CENTER, 0, 1);
    }

    for (int i = 0; i < CAL_MAX_DAYS; i++) {
        cal_cell_t *cell = &s_cells[i];

        lv_obj_t *btn = lv_button_create(s_grid);
        if (btn == NULL) {
            content_destroy();
            return false;
        }
        cell->btn = btn;
        cell->fill = CAL_PAINT_UNSET;
        cell->dot_kind = CAL_PAINT_UNSET;
        lv_obj_remove_style_all(btn);
        lv_obj_set_style_radius(btn, 12, 0);
        lv_obj_set_style_pad_ver(btn, 4, 0);
        lv_obj_set_style_bg_color(btn, UI_COLOR_PRIMARY, 0);
        lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(btn, 0, 0);
        lv_obj_set_style_border_opa(btn, LV_OPA_COVER, 0);
        lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_event_cb(btn, day_clicked_cb, LV_EVENT_CLICKED, (void *)(intptr_t)(i + 1));

        lv_obj_t *label = lv_label_create(btn);
        if (label == NULL) {
            content_destroy();
            return false;
        }
        cell->label = label;
        lv_obj_set_style_text_font(label, ui_font(UI_FONT_BODY), 0);
        lv_obj_set_style_text_color(label, UI_COLOR_TEXT, 0);
        lv_obj_align(label, LV_ALIGN_CENTER, 0, -4);

        lv_obj_t *dot = lv_obj_create(btn);
        if (dot == NULL) {
            content_destroy();
            return false;
        }
        cell->dot = dot;
        lv_obj_remove_style_all(dot);
        lv_obj_set_size(dot, 6, 6);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_TRANSP, 0);
        lv_obj_remove_flag(dot, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(dot, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_align(dot, LV_ALIGN_BOTTOM_MID, 0, -3);
    }

    /* ---- Selected-Day Agenda Bento Card (bottom of Right Column) ---- */
    s_detail = lv_obj_create(s_right_col);
    if (s_detail == NULL) {
        content_destroy();
        return false;
    }
    lv_obj_remove_style_all(s_detail);
    lv_obj_set_width(s_detail, LV_PCT(100));
    lv_obj_set_flex_grow(s_detail, 1);
    page_style_surface(s_detail, UI_CARD_RADIUS);
    lv_obj_set_style_pad_hor(s_detail, 14, 0);
    lv_obj_set_style_pad_ver(s_detail, 12, 0);
    lv_obj_set_style_pad_row(s_detail, 8, 0);
    lv_obj_set_flex_flow(s_detail, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(s_detail, LV_OBJ_FLAG_SCROLLABLE);

    /* Agenda header row */
    lv_obj_t *d_head = lv_obj_create(s_detail);
    lv_obj_remove_style_all(d_head);
    lv_obj_set_width(d_head, LV_PCT(100));
    lv_obj_set_height(d_head, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(d_head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(d_head, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(d_head, LV_OBJ_FLAG_SCROLLABLE);

    s_detail_title = lv_label_create(d_head);
    lv_obj_set_style_text_font(s_detail_title, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(s_detail_title, UI_COLOR_TEXT, 0);
    lv_label_set_text(s_detail_title, "当日日程");

    s_detail_badge = lv_label_create(d_head);
    lv_obj_set_style_text_font(s_detail_badge, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_detail_badge, UI_COLOR_TEXT_MUTED, 0);
    lv_label_set_text(s_detail_badge, "0 项");

    /* Agenda todo list */
    s_detail_list = lv_obj_create(s_detail);
    lv_obj_remove_style_all(s_detail_list);
    lv_obj_set_width(s_detail_list, LV_PCT(100));
    lv_obj_set_flex_grow(s_detail_list, 1);
    lv_obj_set_flex_flow(s_detail_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_detail_list, 6, 0);
    lv_obj_remove_flag(s_detail_list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_detail_list, LV_OBJ_FLAG_HIDDEN);

    for (int i = 0; i < CAL_DETAIL_MAX_LINES; i++) {
        lv_obj_t *row = lv_label_create(s_detail_list);
        if (row == NULL) {
            content_destroy();
            return false;
        }
        lv_obj_set_width(row, LV_PCT(100));
        lv_label_set_long_mode(row, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_style_text_font(row, ui_font(UI_FONT_SMALL), 0);
        lv_obj_set_style_text_color(row, UI_COLOR_TEXT, 0);
        lv_label_set_text(row, "");
        lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
        s_detail_rows[i] = row;
    }

    s_detail_hint = lv_label_create(s_detail);
    lv_obj_set_width(s_detail_hint, LV_PCT(100));
    lv_label_set_long_mode(s_detail_hint, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(s_detail_hint, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_detail_hint, UI_COLOR_TEXT_MUTED, 0);
    lv_label_set_text(s_detail_hint, "点按左侧日期查看当天到期待办");

    return true;
}

/* ------------------------------------------------------------------------ */
/* Page lifecycle                                                            */
/* ------------------------------------------------------------------------ */

static esp_err_t calendar_create(lv_obj_t *parent)
{
    s_parent = parent;
    lv_obj_remove_flag(parent, LV_OBJ_FLAG_SCROLLABLE);

    /* Root 2-column Bento split row */
    lv_obj_t *split = lv_obj_create(parent);
    if (split == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(split);
    lv_obj_set_width(split, LV_PCT(100));
    lv_obj_set_flex_grow(split, 1);
    lv_obj_set_flex_flow(split, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(split, 12, 0);
    lv_obj_remove_flag(split, LV_OBJ_FLAG_SCROLLABLE);

    /* ---- Left Bento Card: Month Controls + Calendar Grid ---- */
    s_left_card = lv_obj_create(split);
    if (s_left_card == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(s_left_card);
    lv_obj_set_flex_grow(s_left_card, 1);
    lv_obj_set_height(s_left_card, LV_PCT(100));
    page_style_surface(s_left_card, UI_CARD_RADIUS);
    lv_obj_set_style_pad_all(s_left_card, 12, 0);
    lv_obj_set_style_pad_row(s_left_card, 6, 0);
    lv_obj_set_flex_flow(s_left_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(s_left_card, LV_OBJ_FLAG_SCROLLABLE);

    /* Compact Month Header Bar inside Left Card */
    lv_obj_t *month_bar = lv_obj_create(s_left_card);
    lv_obj_remove_style_all(month_bar);
    lv_obj_set_width(month_bar, LV_PCT(100));
    lv_obj_set_height(month_bar, UI_TOUCH_MIN);
    lv_obj_set_flex_flow(month_bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(month_bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(month_bar, 8, 0);
    lv_obj_remove_flag(month_bar, LV_OBJ_FLAG_SCROLLABLE);

    (void)page_back_button_create(month_bar);

    lv_obj_t *prev_btn = lv_button_create(month_bar);
    lv_obj_set_size(prev_btn, UI_TOUCH_MIN, UI_TOUCH_MIN);
    page_style_button(prev_btn, UI_COLOR_SURFACE_ALT, UI_COLOR_TEXT, true);
    lv_obj_t *prev_lbl = lv_label_create(prev_btn);
    lv_label_set_text(prev_lbl, LV_SYMBOL_LEFT);
    lv_obj_set_style_text_font(prev_lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_center(prev_lbl);
    lv_obj_add_event_cb(prev_btn, prev_clicked_cb, LV_EVENT_CLICKED, NULL);

    s_month_title = lv_label_create(month_bar);
    lv_obj_set_flex_grow(s_month_title, 1);
    lv_obj_set_style_text_align(s_month_title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_month_title, ui_font(UI_FONT_TITLE), 0);
    lv_obj_set_style_text_color(s_month_title, UI_COLOR_TEXT, 0);
    lv_label_set_text(s_month_title, "");

    lv_obj_t *next_btn = lv_button_create(month_bar);
    lv_obj_set_size(next_btn, UI_TOUCH_MIN, UI_TOUCH_MIN);
    page_style_button(next_btn, UI_COLOR_SURFACE_ALT, UI_COLOR_TEXT, true);
    lv_obj_t *next_lbl = lv_label_create(next_btn);
    lv_label_set_text(next_lbl, LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_font(next_lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_center(next_lbl);
    lv_obj_add_event_cb(next_btn, next_clicked_cb, LV_EVENT_CLICKED, NULL);

    /* ---- Right Bento Column: Live Clock Card + Selected-Day Agenda ---- */
    s_right_col = lv_obj_create(split);
    if (s_right_col == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(s_right_col);
    lv_obj_set_width(s_right_col, 286);
    lv_obj_set_height(s_right_col, LV_PCT(100));
    lv_obj_set_flex_flow(s_right_col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_right_col, 12, 0);
    lv_obj_remove_flag(s_right_col, LV_OBJ_FLAG_SCROLLABLE);

    /* Top Clock Bento Card */
    lv_obj_t *clock_card = lv_obj_create(s_right_col);
    lv_obj_remove_style_all(clock_card);
    lv_obj_set_width(clock_card, LV_PCT(100));
    lv_obj_set_height(clock_card, LV_SIZE_CONTENT);
    page_style_surface(clock_card, UI_CARD_RADIUS);
    lv_obj_set_style_pad_hor(clock_card, 16, 0);
    lv_obj_set_style_pad_ver(clock_card, 14, 0);
    lv_obj_set_style_pad_row(clock_card, 6, 0);
    lv_obj_set_flex_flow(clock_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(clock_card, LV_OBJ_FLAG_SCROLLABLE);

    s_clock = lv_label_create(clock_card);
    lv_obj_set_style_text_font(s_clock, ui_font(UI_FONT_HUGE), 0);
    lv_obj_set_style_text_color(s_clock, UI_COLOR_TEXT_MUTED, 0);
    lv_label_set_text(s_clock, CAL_TIME_UNSYNCED);

    s_date_line = lv_label_create(clock_card);
    lv_obj_set_style_text_font(s_date_line, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(s_date_line, UI_COLOR_TEXT_SUB, 0);
    lv_label_set_text(s_date_line, "时间未同步");

    s_month_due_lbl = lv_label_create(clock_card);
    lv_obj_set_style_text_font(s_month_due_lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_month_due_lbl, UI_COLOR_TEXT_MUTED, 0);
    lv_label_set_text(s_month_due_lbl, "等待校时");

    lv_obj_t *act_row = lv_obj_create(clock_card);
    lv_obj_remove_style_all(act_row);
    lv_obj_set_width(act_row, LV_PCT(100));
    lv_obj_set_height(act_row, UI_TOUCH_MIN);
    lv_obj_set_style_pad_top(act_row, 4, 0);
    lv_obj_set_style_pad_column(act_row, 8, 0);
    lv_obj_set_flex_flow(act_row, LV_FLEX_FLOW_ROW);
    lv_obj_remove_flag(act_row, LV_OBJ_FLAG_SCROLLABLE);

    (void)pill_btn_create(act_row, "回到今天", UI_COLOR_SURFACE_ALT, UI_COLOR_TEXT,
                          today_clicked_cb);
    (void)pill_btn_create(act_row, "校时", UI_COLOR_PRIMARY, UI_COLOR_ON_PRIMARY,
                          refresh_clicked_cb);

    if (!content_create()) {
        return ESP_ERR_NO_MEM;
    }

    (void)ui_event_bind(CALENDAR_EVENT, CALENDAR_EVENT_TIME_SYNCED, UI_PAGE_CALENDAR, 0);
    (void)ui_event_bind(CALENDAR_EVENT, CALENDAR_EVENT_TIMEZONE_CHANGED, UI_PAGE_CALENDAR, 0);
    (void)ui_event_bind(TODO_EVENT, TODO_EVENT_LIST_CHANGED, UI_PAGE_CALENDAR, 0);
    (void)ui_event_subscribe(CALENDAR_EVENT, CALENDAR_EVENT_SYNC_RESULT,
                             sizeof(esp_err_t), calendar_on_sync_result);

    if (!s_have_date) {
        s_year = 2026;
        s_month = 1;
    }
    s_selected_day = 0;
    repaint_page();
    refresh_clock();

    SYS_LOGD(TAG, "calendar page built");
    return ESP_OK;
}

static esp_err_t calendar_on_show(void)
{
    if (!content_create()) {
        SYS_LOGE(TAG, "cannot rebuild the calendar grid");
        return ESP_ERR_NO_MEM;
    }
    refresh_clock();
    repaint_page();
    return ESP_OK;
}

static esp_err_t calendar_on_hide(void)
{
    content_destroy();
    return ESP_OK;
}

static esp_err_t calendar_on_tick(void)
{
    refresh_clock();
    return ESP_OK;
}

static esp_err_t calendar_on_event(int32_t event_id, void *data)
{
    (void)data;

    if (event_id == CALENDAR_EVENT_TIMEZONE_CHANGED) {
        s_marks_valid = false;
        s_paint.valid = false;
    }

    refresh_clock();

    if (page_paint_stale()) {
        repaint_page();
    }
    return ESP_OK;
}

const ui_page_t page_calendar = {
    .id = UI_PAGE_CALENDAR,
    .name = "calendar",
    .create = calendar_create,
    .on_show = calendar_on_show,
    .on_hide = calendar_on_hide,
    .on_tick = calendar_on_tick,
    .on_event = calendar_on_event,
    .tick_period_ms = 1000,
};
