/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file page_calendar.c
 * @brief Dual-tile Calendar & Timetable page via lv_tileview (772x408 zero outer scroll).
 *
 *   - Unified Header (44 px): [Back] [ 月历 | 课表 ] segmented tabs + live summary
 *   - Tile 0 (772x356 px): Editorial 2-column Bento calendar + clock + day agenda
 *   - Tile 1 (772x356 px): Timetable workbench with [ 周览 | 今日 ] dual modes,
 *     < 第 X 周 > stepper, custom-drawn weekly grid (0 child explosion) & detail modal
 */

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_attr.h"

#include "calendar_service.h"
#include "pages_internal.h"
#include "schedule_service.h"
#include "todo_manager.h"

static const char *TAG = "page_calendar";

#define CAL_MAX_DAYS         31
#define CAL_COLS             7
#define CAL_MAX_MARKS        32
#define CAL_DETAIL_MAX_LINES 5
#define CAL_TIME_UNSYNCED    "--:--"

#define SCHED_OBJ_W          748
#define SCHED_OBJ_H          294
#define SCHED_AXIS_W         44
#define SCHED_HDR_H          22
#define SCHED_GRID_H         (SCHED_OBJ_H - SCHED_HDR_H) /* 272 */

/* ---- Schedule dark-gallery 8-color palette ----------------------------- */
typedef struct {
    uint32_t bg_hex;
    uint32_t bar_hex;
} sched_pal_t;

static const sched_pal_t s_sched_pal[8] = {
    { 0x132033, 0x60A5FA }, /* 0: Blue */
    { 0x0F2920, 0x34D399 }, /* 1: Emerald */
    { 0x2B2110, 0xFBBF24 }, /* 2: Amber */
    { 0x221833, 0xA78BFA }, /* 3: Purple */
    { 0x2E1619, 0xF87171 }, /* 4: Coral Red */
    { 0x0F262B, 0x22D3EE }, /* 5: Cyan */
    { 0x1A1D36, 0x818CF8 }, /* 6: Indigo */
    { 0x2D1624, 0xF472B6 }, /* 7: Rose */
};

/* ---- Large schedule snapshot in PSRAM (LVGL task only) ----------------- */
static EXT_RAM_BSS_ATTR schedule_data_t s_sched_view;

/* ---- Top header & tileview shell --------------------------------------- */
static lv_obj_t *s_tab_cal;
static lv_obj_t *s_tab_sched;
static lv_obj_t *s_hdr_summary;
static lv_obj_t *s_tileview;
static lv_obj_t *s_tile_cal;
static lv_obj_t *s_tile_sched;

/* ---- Tile 0 containers ------------------------------------------------- */
static lv_obj_t *s_left_card;
static lv_obj_t *s_right_col;
static lv_obj_t *s_clock;
static lv_obj_t *s_date_line;
static lv_obj_t *s_month_due_lbl;
static lv_obj_t *s_month_title;

/* Dynamic Tile 0 content (destroyed on_hide, rebuilt on_show) */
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
static const char *const s_day_labels[7] = { "周一", "周二", "周三", "周四", "周五", "周六", "周日" };
static const char *const s_day_short[7] = { "一", "二", "三", "四", "五", "六", "日" };

/* ---- Tile 1 containers & state ----------------------------------------- */
static lv_obj_t *s_sched_term;
static lv_obj_t *s_week_btn;
static lv_obj_t *s_week_btn_lbl;
static lv_obj_t *s_btn_mode_week;
static lv_obj_t *s_btn_mode_day;
static lv_obj_t *s_sched_grid;
static lv_obj_t *s_sched_today_box;
static lv_obj_t *s_day_pills[7];
static lv_obj_t *s_today_list;
static lv_obj_t *s_sched_detail_overlay;

static uint8_t s_active_tile;
static bool s_today_mode;
static int s_view_week = 1;
static bool s_view_week_inited;
static uint8_t s_view_day = 1;
static bool s_view_day_inited;
static uint32_t s_rendered_sched_ver;
static int s_rendered_minute = -1;
static int s_rendered_cur_week = -1;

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
static void refresh_schedule_view(bool force);

/* ------------------------------------------------------------------------ */
/* Segmented pill styling helper                                             */
/* ------------------------------------------------------------------------ */

static void style_segmented_pair(lv_obj_t *active, lv_obj_t *inactive)
{
    if (active != NULL) {
        lv_obj_set_style_bg_color(active, UI_COLOR_PRIMARY, 0);
        lv_obj_set_style_bg_opa(active, LV_OPA_COVER, 0);
        lv_obj_t *al = lv_obj_get_child(active, 0);
        if (al != NULL) {
            lv_obj_set_style_text_color(al, UI_COLOR_ON_PRIMARY, 0);
        }
    }
    if (inactive != NULL) {
        lv_obj_set_style_bg_opa(inactive, LV_OPA_TRANSP, 0);
        lv_obj_t *il = lv_obj_get_child(inactive, 0);
        if (il != NULL) {
            lv_obj_set_style_text_color(il, UI_COLOR_TEXT_SUB, 0);
        }
    }
}

static void update_tab_buttons(void)
{
    if (s_tab_cal == NULL || s_tab_sched == NULL) {
        return;
    }
    if (s_active_tile == 1) {
        style_segmented_pair(s_tab_sched, s_tab_cal);
    } else {
        style_segmented_pair(s_tab_cal, s_tab_sched);
    }
}

static void update_header_summary(void)
{
    if (s_hdr_summary == NULL) {
        return;
    }

    char text[48] = "未校时";
    if (calendar_time_synced()) {
        struct tm now = { 0 };
        if (calendar_get_now(&now) == ESP_OK) {
            const int cw = schedule_current_week();
            const char *wd = (now.tm_wday >= 0 && now.tm_wday < 7)
                                 ? s_week_names[now.tm_wday] : "?";
            if (s_sched_view.valid && cw > 0 && cw <= (int)s_sched_view.max_week) {
                snprintf(text, sizeof(text), "第 %d 周 · 周%s", cw, wd);
            } else {
                snprintf(text, sizeof(text), "%04d-%02d-%02d · 周%s",
                         now.tm_year + 1900, now.tm_mon + 1, now.tm_mday, wd);
            }
        }
    }

    const char *cur = lv_label_get_text(s_hdr_summary);
    if (cur == NULL || strcmp(cur, text) != 0) {
        lv_label_set_text(s_hdr_summary, text);
    }
}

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
/* Tile 0: Month Grid & Agenda                                               */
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
        snprintf(line, sizeof(line), "还有 %u 项待办...", (unsigned)(total - body));
        detail_row_paint((int)used, line, UI_COLOR_TEXT_SUB);
        used++;
    }

    for (size_t i = used; i < CAL_DETAIL_MAX_LINES; i++) {
        if (s_detail_rows[i] != NULL) {
            lv_obj_add_flag(s_detail_rows[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
}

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
/* Tile 1: Schedule Helpers, Weekly Grid & Today Timeline                    */
/* ------------------------------------------------------------------------ */

typedef struct {
    int cols;
    int col_w;
    int grid_x0;
    int vis_nodes;
} sched_grid_geom_t;

static uint8_t today_wday_1_7(void)
{
    struct tm now = { 0 };
    if (calendar_get_now(&now) != ESP_OK) {
        return 1;
    }
    return (now.tm_wday == 0) ? 7u : (uint8_t)now.tm_wday;
}

static uint16_t now_minutes_day(bool *out_synced)
{
    struct tm now = { 0 };
    if (!calendar_time_synced() || calendar_get_now(&now) != ESP_OK) {
        if (out_synced) *out_synced = false;
        return 0;
    }
    if (out_synced) *out_synced = true;
    return (uint16_t)(now.tm_hour * 60 + now.tm_min);
}

static void fit_label_to_px(const char *src, int max_px, char *out, size_t out_len)
{
    if (out == NULL || out_len == 0) {
        return;
    }
    out[0] = '\0';
    if (src == NULL || src[0] == '\0' || max_px < 16) {
        return;
    }

    /* UI_FONT_SMALL is 16 px: fullwidth/UTF-8 ~= 16 px (2 units), ASCII ~= 9 px (1 unit). */
    const int budget_units = (max_px * 2) / 16;
    int used_units = 0;
    size_t i = 0;
    size_t o = 0;
    const size_t src_len = strlen(src);
    bool truncated = false;

    while (i < src_len) {
        const unsigned char c = (unsigned char)src[i];
        size_t clen = 1;
        int cunits = 1;
        if ((c & 0x80u) == 0u) {
            clen = 1;
            cunits = (c >= 'A' && c <= 'Z') ? 2 : 1;
        } else if ((c & 0xE0u) == 0xC0u) {
            clen = 2;
            cunits = 2;
        } else if ((c & 0xF0u) == 0xE0u) {
            clen = 3;
            cunits = 2;
        } else if ((c & 0xF8u) == 0xF0u) {
            clen = 4;
            cunits = 2;
        }
        if (i + clen > src_len) {
            break;
        }
        if (used_units + cunits > budget_units || o + clen + 4 >= out_len) {
            truncated = true;
            break;
        }
        memcpy(out + o, src + i, clen);
        o += clen;
        i += clen;
        used_units += cunits;
    }
    out[o] = '\0';

    if (truncated && o >= 3 && o + 2 < out_len) {
        /* Replace last glyph with ASCII '..' if space allows */
        while (o > 0 && ((unsigned char)out[o - 1] & 0xC0u) == 0x80u) {
            o--;
        }
        if (o > 0) {
            o--;
        }
        out[o++] = '.';
        out[o++] = '.';
        out[o] = '\0';
    }
}

static sched_grid_geom_t current_sched_geom(void)
{
    bool need_wknd = s_sched_view.show_weekend;
    int max_end_node = 0;

    if (s_sched_view.valid) {
        for (uint16_t i = 0; i < s_sched_view.item_count && i < SCHEDULE_MAX_ITEMS; i++) {
            const schedule_item_t *it = &s_sched_view.items[i];
            if (!schedule_item_active_in_week(it, s_view_week)) {
                continue;
            }
            const int end_n = (int)it->start_node + (int)(it->step > 0 ? it->step : 1) - 1;
            if (end_n > max_end_node) {
                max_end_node = end_n;
            }
        }
    }

    int vis_nodes = (max_end_node > 10) ? max_end_node : 10;
    const int nc = (s_sched_view.node_count > 0 && s_sched_view.node_count <= SCHEDULE_MAX_NODES)
                       ? (int)s_sched_view.node_count : 12;
    if (vis_nodes > nc) {
        vis_nodes = nc;
    }
    if (vis_nodes < 6) {
        vis_nodes = 6;
    }

    const int cols = need_wknd ? 7 : 5;
    const int col_w = (cols == 7) ? 100 : 140;
    const int grid_w = cols * col_w;
    const int avail = SCHED_OBJ_W - SCHED_AXIS_W;
    const int x_ofs = (avail > grid_w) ? ((avail - grid_w) / 2) : 0;

    const sched_grid_geom_t g = {
        .cols = cols,
        .col_w = col_w,
        .grid_x0 = SCHED_AXIS_W + x_ofs,
        .vis_nodes = vis_nodes,
    };
    return g;
}

static void sched_detail_close(void)
{
    if (s_sched_detail_overlay != NULL) {
        lv_obj_delete(s_sched_detail_overlay);
        s_sched_detail_overlay = NULL;
    }
}

static void sched_detail_close_cb(lv_event_t *e)
{
    (void)e;
    sched_detail_close();
}

static void sched_detail_backdrop_cb(lv_event_t *e)
{
    if (lv_event_get_target(e) == s_sched_detail_overlay) {
        sched_detail_close();
    }
}

static void open_sched_detail_modal(const schedule_item_t *it)
{
    if (it == NULL) {
        return;
    }
    sched_detail_close();

    lv_obj_t *ov = lv_obj_create(lv_layer_top());
    if (ov == NULL) {
        return;
    }
    lv_obj_remove_style_all(ov);
    lv_obj_set_size(ov, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(ov, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(ov, LV_OPA_70, 0);
    lv_obj_add_flag(ov, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(ov, sched_detail_backdrop_cb, LV_EVENT_CLICKED, NULL);
    s_sched_detail_overlay = ov;

    lv_obj_t *card = lv_obj_create(ov);
    if (card == NULL) {
        sched_detail_close();
        return;
    }
    lv_obj_remove_style_all(card);
    lv_obj_set_width(card, 520);
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    page_style_surface(card, UI_CARD_RADIUS + 2);
    lv_obj_set_style_border_color(card, UI_COLOR_BORDER_STRONG, 0);
    lv_obj_set_style_pad_all(card, 20, 0);
    lv_obj_set_style_pad_row(card, 10, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(card);

    const sched_pal_t pal = s_sched_pal[it->color_idx % 8u];
    const lv_color_t bar_col = lv_color_hex(pal.bar_hex);

    /* Top badges */
    lv_obj_t *top = lv_obj_create(card);
    lv_obj_remove_style_all(top);
    lv_obj_set_width(top, LV_PCT(100));
    lv_obj_set_height(top, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(top, 8, 0);
    lv_obj_remove_flag(top, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *dot = lv_obj_create(top);
    lv_obj_remove_style_all(dot);
    lv_obj_set_size(dot, 10, 10);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(dot, bar_col, 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);

    const uint8_t end_n = (uint8_t)(it->start_node + (it->step > 0 ? it->step : 1) - 1);
    const char *dname = (it->day >= 1 && it->day <= 7) ? s_day_labels[it->day - 1] : "未知";
    char meta_buf[48];
    if (it->step > 1) {
        snprintf(meta_buf, sizeof(meta_buf), "%s · 第 %u-%u 节",
                 dname, (unsigned)it->start_node, (unsigned)end_n);
    } else {
        snprintf(meta_buf, sizeof(meta_buf), "%s · 第 %u 节", dname, (unsigned)it->start_node);
    }
    lv_obj_t *meta_lbl = lv_label_create(top);
    lv_label_set_text(meta_lbl, meta_buf);
    lv_obj_set_style_text_font(meta_lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(meta_lbl, bar_col, 0);

    /* Course title */
    lv_obj_t *ttl = lv_label_create(card);
    lv_label_set_text(ttl, it->name);
    lv_obj_set_width(ttl, LV_PCT(100));
    lv_label_set_long_mode(ttl, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(ttl, ui_font(UI_FONT_TITLE), 0);
    lv_obj_set_style_text_color(ttl, UI_COLOR_TEXT, 0);

    /* Detail lines */
    uint16_t sm = 0, em = 0;
    schedule_item_time_range(&s_sched_view, it, &sm, &em);
    const char *wtype_str = (it->week_type == 1) ? "单周"
                            : (it->week_type == 2) ? "双周" : "每周";
    char info_buf[192];
    snprintf(info_buf, sizeof(info_buf),
             "时间：%02u:%02u - %02u:%02u\n"
             "教室：%s\n"
             "教师：%s\n"
             "周次：第 %u-%u 周 · %s",
             (unsigned)(sm / 60u), (unsigned)(sm % 60u),
             (unsigned)(em / 60u), (unsigned)(em % 60u),
             it->room[0] ? it->room : "未填",
             it->teacher[0] ? it->teacher : "未填",
             (unsigned)it->start_week, (unsigned)it->end_week, wtype_str);

    lv_obj_t *info_lbl = lv_label_create(card);
    lv_label_set_text(info_lbl, info_buf);
    lv_obj_set_width(info_lbl, LV_PCT(100));
    lv_label_set_long_mode(info_lbl, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(info_lbl, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(info_lbl, UI_COLOR_TEXT_SUB, 0);

    lv_obj_t *close_btn = lv_button_create(card);
    lv_obj_set_width(close_btn, LV_PCT(100));
    lv_obj_set_height(close_btn, UI_TOUCH_MIN);
    page_style_button(close_btn, UI_COLOR_PRIMARY, UI_COLOR_ON_PRIMARY, true);
    lv_obj_t *close_lbl = lv_label_create(close_btn);
    lv_label_set_text(close_lbl, "关闭");
    lv_obj_set_style_text_font(close_lbl, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(close_lbl, UI_COLOR_ON_PRIMARY, 0);
    lv_obj_center(close_lbl);
    lv_obj_add_event_cb(close_btn, sched_detail_close_cb, LV_EVENT_CLICKED, NULL);
}

static void sched_grid_draw_cb(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    if (obj == NULL || layer == NULL) {
        return;
    }

    lv_area_t coords;
    lv_obj_get_coords(obj, &coords);

    const sched_grid_geom_t g = current_sched_geom();
    const int32_t gx0 = coords.x1 + g.grid_x0;
    const int32_t gy0 = coords.y1 + SCHED_HDR_H;
    const int32_t grid_w = g.cols * g.col_w;
    const lv_font_t *sm_font = ui_font(UI_FONT_SMALL);

    bool synced = false;
    const uint16_t now_min = now_minutes_day(&synced);
    const uint8_t today_wd = today_wday_1_7();
    const int cur_week = schedule_current_week();
    const bool is_cur_week = synced && (cur_week > 0) && (s_view_week == cur_week);

    /* 1. Top weekday headers (22 px) */
    lv_draw_rect_dsc_t pill_dsc;
    lv_draw_rect_dsc_init(&pill_dsc);
    pill_dsc.radius = 6;
    pill_dsc.bg_color = lv_color_hex(0x0E4429);
    pill_dsc.bg_opa = LV_OPA_COVER;
    pill_dsc.border_width = 1;
    pill_dsc.border_color = UI_COLOR_SUCCESS;
    pill_dsc.border_opa = LV_OPA_COVER;

    lv_draw_label_dsc_t hdsc;
    lv_draw_label_dsc_init(&hdsc);
    hdsc.font = sm_font;
    hdsc.opa = LV_OPA_COVER;
    hdsc.align = LV_TEXT_ALIGN_CENTER;
    hdsc.text_static = 1;

    for (int c = 0; c < g.cols; c++) {
        const bool is_today_col = synced && ((c + 1) == (int)today_wd);
        const int32_t cx1 = gx0 + c * g.col_w;
        if (is_today_col) {
            lv_area_t pa = { cx1 + 10, coords.y1 + 1, cx1 + g.col_w - 11, coords.y1 + SCHED_HDR_H - 2 };
            lv_draw_rect(layer, &pill_dsc, &pa);
            hdsc.color = UI_COLOR_SUCCESS;
        } else {
            hdsc.color = (c >= 5) ? UI_COLOR_WARNING : UI_COLOR_TEXT_SUB;
        }
        hdsc.text = s_day_labels[c];
        lv_area_t ha = { cx1, coords.y1 + 2, cx1 + g.col_w - 1, coords.y1 + SCHED_HDR_H };
        lv_draw_label(layer, &hdsc, &ha);
    }

    /* 2. Grid lines */
    lv_draw_rect_dsc_t line_dsc;
    lv_draw_rect_dsc_init(&line_dsc);
    line_dsc.bg_color = UI_COLOR_BORDER;
    line_dsc.bg_opa = LV_OPA_60;

    for (int c = 0; c <= g.cols; c++) {
        const int32_t lx = gx0 + c * g.col_w;
        lv_area_t la = { lx, gy0, lx, gy0 + SCHED_GRID_H - 1 };
        lv_draw_rect(layer, &line_dsc, &la);
    }

    for (int r = 0; r <= g.vis_nodes; r++) {
        const int32_t ly = gy0 + (r * SCHED_GRID_H) / g.vis_nodes;
        line_dsc.bg_opa = (r % 2 == 0) ? LV_OPA_60 : LV_OPA_30;
        lv_area_t la = { gx0, ly, gx0 + grid_w - 1, ly };
        lv_draw_rect(layer, &line_dsc, &la);
    }

    /* 3. Left node axis (44 px): pair top shows HH:MM, pair bottom shows N-M */
    lv_draw_label_dsc_t adsc;
    lv_draw_label_dsc_init(&adsc);
    adsc.font = sm_font;
    adsc.color = UI_COLOR_TEXT_MUTED;
    adsc.opa = LV_OPA_COVER;
    adsc.align = LV_TEXT_ALIGN_RIGHT;
    adsc.text_local = 1;

    for (int n = 0; n < g.vis_nodes; n++) {
        const int32_t ry1 = gy0 + (n * SCHED_GRID_H) / g.vis_nodes;
        const int32_t ry2 = gy0 + ((n + 1) * SCHED_GRID_H) / g.vis_nodes;
        char abuf[16];
        if ((n % 2) == 0) {
            const uint16_t sm = s_sched_view.nodes[n].start_min;
            snprintf(abuf, sizeof(abuf), "%02u:%02u",
                     (unsigned)(sm / 60u), (unsigned)(sm % 60u));
            adsc.color = UI_COLOR_TEXT_SUB;
        } else {
            snprintf(abuf, sizeof(abuf), "%d-%d", n, n + 1);
            adsc.color = UI_COLOR_TEXT_MUTED;
        }
        adsc.text = abuf;
        lv_area_t aa = {
            coords.x1,
            ry1 + ((ry2 - ry1) > 18 ? ((ry2 - ry1 - 18) / 2) : 0),
            gx0 - 5,
            ry2,
        };
        lv_draw_label(layer, &adsc, &aa);
    }

    /* 4. Empty state */
    if (!s_sched_view.valid || s_sched_view.item_count == 0) {
        lv_draw_label_dsc_t edsc;
        lv_draw_label_dsc_init(&edsc);
        edsc.font = ui_font(UI_FONT_BODY);
        edsc.color = UI_COLOR_TEXT_MUTED;
        edsc.opa = LV_OPA_COVER;
        edsc.align = LV_TEXT_ALIGN_CENTER;
        edsc.text_static = 1;
        edsc.text = "尚未导入课表 · 可在网页上位机或手机 App 导入 WakeUp / JSON";
        lv_area_t ea = { gx0 + 16, gy0 + (SCHED_GRID_H / 2) - 16, gx0 + grid_w - 16, gy0 + SCHED_GRID_H };
        lv_draw_label(layer, &edsc, &ea);
        return;
    }

    /* 5. Course blocks */
    lv_draw_rect_dsc_t box_dsc;
    lv_draw_rect_dsc_init(&box_dsc);
    box_dsc.bg_opa = LV_OPA_COVER;
    box_dsc.radius = 6;

    lv_draw_rect_dsc_t bar_dsc;
    lv_draw_rect_dsc_init(&bar_dsc);
    bar_dsc.bg_opa = LV_OPA_COVER;
    bar_dsc.radius = 2;

    lv_draw_label_dsc_t tdsc;
    lv_draw_label_dsc_init(&tdsc);
    tdsc.font = sm_font;
    tdsc.opa = LV_OPA_COVER;
    tdsc.text_local = 1;

    for (uint16_t i = 0; i < s_sched_view.item_count && i < SCHEDULE_MAX_ITEMS; i++) {
        const schedule_item_t *it = &s_sched_view.items[i];
        if (!schedule_item_active_in_week(it, s_view_week)) {
            continue;
        }
        if (it->day < 1 || it->day > (uint8_t)g.cols || it->start_node > (uint8_t)g.vis_nodes) {
            continue;
        }

        const int snode = (it->start_node >= 1) ? (int)it->start_node : 1;
        int enode = snode + (int)(it->step > 0 ? it->step : 1) - 1;
        if (enode > g.vis_nodes) {
            enode = g.vis_nodes;
        }

        const int32_t cx1 = gx0 + ((int)it->day - 1) * g.col_w + 2;
        const int32_t cx2 = gx0 + (int)it->day * g.col_w - 3;
        const int32_t cy1 = gy0 + ((snode - 1) * SCHED_GRID_H) / g.vis_nodes + 1;
        const int32_t cy2 = gy0 + (enode * SCHED_GRID_H) / g.vis_nodes - 2;
        const int32_t cell_h = cy2 - cy1 + 1;
        const int32_t text_w = cx2 - (cx1 + 8) - 2;
        if (cell_h < 14 || text_w < 20) {
            continue;
        }

        uint16_t sm = 0, em = 0;
        schedule_item_time_range(&s_sched_view, it, &sm, &em);
        const bool is_live = is_cur_week && (it->day == today_wd) &&
                             (sm > 0 || em > 0) && (now_min >= sm && now_min < em);

        const sched_pal_t pal = s_sched_pal[it->color_idx % 8u];
        box_dsc.bg_color = lv_color_hex(pal.bg_hex);
        if (is_live) {
            box_dsc.border_width = 2;
            box_dsc.border_color = UI_COLOR_PRIMARY;
            box_dsc.border_opa = LV_OPA_COVER;
        } else {
            box_dsc.border_width = 1;
            box_dsc.border_color = lv_color_hex(pal.bar_hex);
            box_dsc.border_opa = LV_OPA_30;
        }

        lv_area_t ba = { cx1, cy1, cx2, cy2 };
        lv_draw_rect(layer, &box_dsc, &ba);

        bar_dsc.bg_color = lv_color_hex(pal.bar_hex);
        lv_area_t bar_a = { cx1 + 2, cy1 + 4, cx1 + 4, cy2 - 4 };
        if (bar_a.y2 >= bar_a.y1) {
            lv_draw_rect(layer, &bar_dsc, &bar_a);
        }

        char line1[64];
        fit_label_to_px(it->name, text_w, line1, sizeof(line1));
        tdsc.color = UI_COLOR_TEXT;
        tdsc.text = line1;
        lv_area_t l1a = { cx1 + 8, cy1 + 3, cx2 - 3, LV_MIN(cy2 - 1, cy1 + 22) };
        lv_draw_label(layer, &tdsc, &l1a);

        if (cell_h >= 40 && it->room[0] != '\0') {
            char line2[48];
            fit_label_to_px(it->room, text_w, line2, sizeof(line2));
            tdsc.color = UI_COLOR_TEXT_SUB;
            tdsc.text = line2;
            lv_area_t l2a = { cx1 + 8, cy1 + 22, cx2 - 3, cy2 - 2 };
            lv_draw_label(layer, &tdsc, &l2a);
        }
    }
}

static void sched_grid_clicked_cb(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target(e);
    lv_indev_t *indev = lv_indev_active();
    if (obj == NULL || indev == NULL || !s_sched_view.valid) {
        return;
    }

    lv_point_t pt;
    lv_indev_get_point(indev, &pt);

    lv_area_t coords;
    lv_obj_get_coords(obj, &coords);

    const sched_grid_geom_t g = current_sched_geom();
    const int32_t rx = pt.x - (coords.x1 + g.grid_x0);
    const int32_t ry = pt.y - (coords.y1 + SCHED_HDR_H);
    const int32_t grid_w = g.cols * g.col_w;
    if (rx < 0 || ry < 0 || rx >= grid_w || ry >= SCHED_GRID_H) {
        return;
    }

    const uint8_t day = (uint8_t)(rx / g.col_w + 1);
    const uint8_t node = (uint8_t)((ry * g.vis_nodes) / SCHED_GRID_H + 1);

    for (uint16_t i = 0; i < s_sched_view.item_count && i < SCHEDULE_MAX_ITEMS; i++) {
        const schedule_item_t *it = &s_sched_view.items[i];
        if (it->day != day || !schedule_item_active_in_week(it, s_view_week)) {
            continue;
        }
        const uint8_t end_n = (uint8_t)(it->start_node + (it->step > 0 ? it->step : 1) - 1);
        if (node >= it->start_node && node <= end_n) {
            open_sched_detail_modal(it);
            return;
        }
    }
}

static void today_card_clicked_cb(lv_event_t *e)
{
    const size_t idx = (size_t)(intptr_t)lv_event_get_user_data(e);
    if (!s_sched_view.valid || idx >= s_sched_view.item_count) {
        return;
    }
    open_sched_detail_modal(&s_sched_view.items[idx]);
}

static void update_day_pills(void)
{
    for (int d = 0; d < 7; d++) {
        lv_obj_t *btn = s_day_pills[d];
        if (btn == NULL) {
            continue;
        }
        const bool sel = ((d + 1) == (int)s_view_day);
        if (sel) {
            lv_obj_set_style_bg_color(btn, UI_COLOR_PRIMARY, 0);
            lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(btn, 0, 0);
            lv_obj_t *lbl = lv_obj_get_child(btn, 0);
            if (lbl) lv_obj_set_style_text_color(lbl, UI_COLOR_ON_PRIMARY, 0);
        } else {
            lv_obj_set_style_bg_color(btn, UI_COLOR_PILL_BG, 0);
            lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(btn, 1, 0);
            lv_obj_set_style_border_color(btn, UI_COLOR_BORDER, 0);
            lv_obj_t *lbl = lv_obj_get_child(btn, 0);
            if (lbl) lv_obj_set_style_text_color(lbl, UI_COLOR_TEXT_SUB, 0);
        }
    }
}

static void rebuild_today_list(void)
{
    if (s_today_list == NULL) {
        return;
    }
    lv_obj_clean(s_today_list);
    update_day_pills();

    if (!s_sched_view.valid || s_sched_view.item_count == 0) {
        lv_obj_t *emp = lv_label_create(s_today_list);
        lv_label_set_text(emp, "尚未导入课表 · 可在网页上位机或手机 App 导入 WakeUp / JSON");
        lv_obj_set_style_text_font(emp, ui_font(UI_FONT_BODY), 0);
        lv_obj_set_style_text_color(emp, UI_COLOR_TEXT_MUTED, 0);
        return;
    }

    uint16_t matched[SCHEDULE_MAX_ITEMS];
    size_t mcount = 0;
    for (uint16_t i = 0; i < s_sched_view.item_count && i < SCHEDULE_MAX_ITEMS; i++) {
        const schedule_item_t *it = &s_sched_view.items[i];
        if (it->day == s_view_day && schedule_item_active_in_week(it, s_view_week)) {
            matched[mcount++] = i;
        }
    }

    /* Insertion sort by start_node */
    for (size_t i = 1; i < mcount; i++) {
        const uint16_t key = matched[i];
        size_t j = i;
        while (j > 0 && s_sched_view.items[matched[j - 1]].start_node >
                            s_sched_view.items[key].start_node) {
            matched[j] = matched[j - 1];
            j--;
        }
        matched[j] = key;
    }

    if (mcount == 0) {
        lv_obj_t *emp = lv_label_create(s_today_list);
        lv_label_set_text(emp, "今日无课 · 享受自由时光");
        lv_obj_set_style_text_font(emp, ui_font(UI_FONT_BODY), 0);
        lv_obj_set_style_text_color(emp, UI_COLOR_TEXT_MUTED, 0);
        return;
    }

    bool synced = false;
    const uint16_t now_min = now_minutes_day(&synced);
    const int cw = schedule_current_week();
    const bool is_today_live_day = synced && (cw > 0) && (s_view_week == cw) &&
                                   (s_view_day == today_wday_1_7());

    /* Find first upcoming class index for "下一节" badge */
    size_t next_pos = SIZE_MAX;
    if (is_today_live_day) {
        for (size_t k = 0; k < mcount; k++) {
            uint16_t sm = 0, em = 0;
            schedule_item_time_range(&s_sched_view, &s_sched_view.items[matched[k]], &sm, &em);
            if (sm > now_min) {
                next_pos = k;
                break;
            }
        }
    }

    for (size_t k = 0; k < mcount; k++) {
        const uint16_t idx = matched[k];
        const schedule_item_t *it = &s_sched_view.items[idx];
        const sched_pal_t pal = s_sched_pal[it->color_idx % 8u];
        uint16_t sm = 0, em = 0;
        schedule_item_time_range(&s_sched_view, it, &sm, &em);

        lv_obj_t *card = lv_obj_create(s_today_list);
        if (card == NULL) {
            break;
        }
        lv_obj_remove_style_all(card);
        lv_obj_set_width(card, LV_PCT(100));
        lv_obj_set_height(card, 64);
        lv_obj_set_style_bg_color(card, UI_COLOR_PILL_BG, 0);
        lv_obj_set_style_bg_color(card, UI_COLOR_SURFACE_ALT, LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(card, 1, 0);
        lv_obj_set_style_border_color(card, UI_COLOR_BORDER, 0);
        lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(card, 12, 0);
        lv_obj_set_style_pad_hor(card, 12, 0);
        lv_obj_set_style_pad_ver(card, 8, 0);
        lv_obj_set_style_pad_column(card, 12, 0);
        lv_obj_set_flex_flow(card, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(card, today_card_clicked_cb, LV_EVENT_SHORT_CLICKED,
                            (void *)(intptr_t)idx);

        /* Left colored accent bar */
        lv_obj_t *bar = lv_obj_create(card);
        lv_obj_remove_style_all(bar);
        lv_obj_set_size(bar, 4, 40);
        lv_obj_set_style_radius(bar, 2, 0);
        lv_obj_set_style_bg_color(bar, lv_color_hex(pal.bar_hex), 0);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
        lv_obj_remove_flag(bar, LV_OBJ_FLAG_CLICKABLE);

        /* Time & period column */
        lv_obj_t *tcol = lv_obj_create(card);
        lv_obj_remove_style_all(tcol);
        lv_obj_set_size(tcol, 108, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(tcol, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(tcol, 2, 0);
        lv_obj_remove_flag(tcol, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(tcol, LV_OBJ_FLAG_CLICKABLE);

        char tbuf[24];
        snprintf(tbuf, sizeof(tbuf), "%02u:%02u-%02u:%02u",
                 (unsigned)(sm / 60u), (unsigned)(sm % 60u),
                 (unsigned)(em / 60u), (unsigned)(em % 60u));
        lv_obj_t *tlbl = lv_label_create(tcol);
        lv_label_set_text(tlbl, tbuf);
        lv_obj_set_style_text_font(tlbl, ui_font(UI_FONT_SMALL), 0);
        lv_obj_set_style_text_color(tlbl, UI_COLOR_TEXT, 0);

        const uint8_t end_n = (uint8_t)(it->start_node + (it->step > 0 ? it->step : 1) - 1);
        char nbuf[24];
        if (it->step > 1) {
            snprintf(nbuf, sizeof(nbuf), "第 %u-%u 节",
                     (unsigned)it->start_node, (unsigned)end_n);
        } else {
            snprintf(nbuf, sizeof(nbuf), "第 %u 节", (unsigned)it->start_node);
        }
        lv_obj_t *nlbl = lv_label_create(tcol);
        lv_label_set_text(nlbl, nbuf);
        lv_obj_set_style_text_font(nlbl, ui_font(UI_FONT_SMALL), 0);
        lv_obj_set_style_text_color(nlbl, UI_COLOR_TEXT_MUTED, 0);

        /* Center course name + room/teacher */
        lv_obj_t *mcol = lv_obj_create(card);
        lv_obj_remove_style_all(mcol);
        lv_obj_set_flex_grow(mcol, 1);
        lv_obj_set_height(mcol, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(mcol, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(mcol, 2, 0);
        lv_obj_remove_flag(mcol, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(mcol, LV_OBJ_FLAG_CLICKABLE);

        lv_obj_t *clbl = lv_label_create(mcol);
        lv_label_set_text(clbl, it->name);
        lv_obj_set_width(clbl, LV_PCT(100));
        lv_label_set_long_mode(clbl, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_style_text_font(clbl, ui_font(UI_FONT_BODY), 0);
        lv_obj_set_style_text_color(clbl, UI_COLOR_TEXT, 0);

        char sub_buf[72];
        if (it->room[0] && it->teacher[0]) {
            snprintf(sub_buf, sizeof(sub_buf), "%s · %s", it->room, it->teacher);
        } else if (it->room[0]) {
            strlcpy(sub_buf, it->room, sizeof(sub_buf));
        } else if (it->teacher[0]) {
            strlcpy(sub_buf, it->teacher, sizeof(sub_buf));
        } else {
            snprintf(sub_buf, sizeof(sub_buf), "第 %u-%u 周",
                     (unsigned)it->start_week, (unsigned)it->end_week);
        }
        lv_obj_t *slbl = lv_label_create(mcol);
        lv_label_set_text(slbl, sub_buf);
        lv_obj_set_width(slbl, LV_PCT(100));
        lv_label_set_long_mode(slbl, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_style_text_font(slbl, ui_font(UI_FONT_SMALL), 0);
        lv_obj_set_style_text_color(slbl, UI_COLOR_TEXT_SUB, 0);

        /* Right live status pill */
        if (is_today_live_day) {
            const char *st_txt = "待上课";
            lv_color_t st_col = UI_COLOR_ACCENT;
            if (now_min >= sm && now_min < em) {
                st_txt = "上课中";
                st_col = UI_COLOR_SUCCESS;
            } else if (k == next_pos) {
                st_txt = "下一节";
                st_col = UI_COLOR_WARNING;
            } else if (now_min >= em) {
                st_txt = "已结束";
                st_col = UI_COLOR_TEXT_MUTED;
            }

            lv_obj_t *pill = lv_obj_create(card);
            lv_obj_remove_style_all(pill);
            lv_obj_set_size(pill, LV_SIZE_CONTENT, 24);
            lv_obj_set_style_bg_color(pill, UI_COLOR_SURFACE, 0);
            lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(pill, 1, 0);
            lv_obj_set_style_border_color(pill, st_col, 0);
            lv_obj_set_style_border_opa(pill, LV_OPA_COVER, 0);
            lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_pad_hor(pill, 9, 0);
            lv_obj_set_flex_flow(pill, LV_FLEX_FLOW_ROW);
            lv_obj_set_flex_align(pill, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                                  LV_FLEX_ALIGN_CENTER);
            lv_obj_remove_flag(pill, LV_OBJ_FLAG_CLICKABLE);

            lv_obj_t *plbl = lv_label_create(pill);
            lv_label_set_text(plbl, st_txt);
            lv_obj_set_style_text_font(plbl, ui_font(UI_FONT_SMALL), 0);
            lv_obj_set_style_text_color(plbl, st_col, 0);
        }
    }
}

static void update_sched_controls(void)
{
    if (s_sched_term != NULL) {
        const char *t = (s_sched_view.valid && s_sched_view.term_name[0])
                            ? s_sched_view.term_name : "课程表";
        if (strcmp(lv_label_get_text(s_sched_term), t) != 0) {
            lv_label_set_text(s_sched_term, t);
        }
    }

    const int cw = schedule_current_week();
    const bool is_cur = (cw > 0) && (s_view_week == cw);
    if (s_week_btn != NULL && s_week_btn_lbl != NULL) {
        char wbuf[24];
        snprintf(wbuf, sizeof(wbuf), "第 %d 周", s_view_week);
        if (strcmp(lv_label_get_text(s_week_btn_lbl), wbuf) != 0) {
            lv_label_set_text(s_week_btn_lbl, wbuf);
        }
        const lv_color_t col = is_cur ? UI_COLOR_SUCCESS
                                      : (cw > 0 ? UI_COLOR_WARNING : UI_COLOR_BORDER_STRONG);
        lv_obj_set_style_border_color(s_week_btn, col, 0);
        lv_obj_set_style_text_color(s_week_btn_lbl,
                                    is_cur ? UI_COLOR_SUCCESS
                                           : (cw > 0 ? UI_COLOR_WARNING : UI_COLOR_TEXT),
                                    0);
    }

    if (s_btn_mode_week != NULL && s_btn_mode_day != NULL) {
        if (s_today_mode) {
            style_segmented_pair(s_btn_mode_day, s_btn_mode_week);
        } else {
            style_segmented_pair(s_btn_mode_week, s_btn_mode_day);
        }
    }

    if (s_sched_grid != NULL && s_sched_today_box != NULL) {
        if (s_today_mode) {
            lv_obj_add_flag(s_sched_grid, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(s_sched_today_box, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_sched_today_box, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(s_sched_grid, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void refresh_schedule_view(bool force)
{
    if (s_sched_grid == NULL) {
        return;
    }

    const uint32_t ver = schedule_version();
    const int cw = schedule_current_week();
    const int min_now = (int)now_minutes_day(NULL);

    if (!force && ver == s_rendered_sched_ver && cw == s_rendered_cur_week &&
        min_now == s_rendered_minute) {
        return;
    }

    const bool data_changed = force || (ver != s_rendered_sched_ver);
    s_rendered_sched_ver = ver;
    s_rendered_cur_week = cw;
    s_rendered_minute = min_now;

    if (data_changed) {
        const bool was_valid = s_sched_view.valid;
        (void)schedule_get(&s_sched_view);
        if (!s_view_week_inited || (!was_valid && s_sched_view.valid)) {
            s_view_week = (cw > 0 && cw <= (int)s_sched_view.max_week) ? cw : 1;
            s_view_week_inited = true;
        }
        if (!s_view_day_inited) {
            s_view_day = today_wday_1_7();
            s_view_day_inited = true;
        }
    }

    if (s_view_week < 1) s_view_week = 1;
    const int maxw = (s_sched_view.max_week >= 1 && s_sched_view.max_week <= 30)
                         ? (int)s_sched_view.max_week : 20;
    if (s_view_week > maxw) {
        s_view_week = maxw;
    }

    update_sched_controls();
    update_header_summary();

    if (s_today_mode) {
        rebuild_today_list();
    } else {
        lv_obj_invalidate(s_sched_grid);
    }
}

/* ------------------------------------------------------------------------ */
/* Navigation & Event Callbacks                                              */
/* ------------------------------------------------------------------------ */

static void tab_cal_clicked_cb(lv_event_t *e)
{
    (void)e;
    if (s_tileview == NULL) {
        return;
    }
    s_active_tile = 0;
    update_tab_buttons();
    lv_tileview_set_tile_by_index(s_tileview, 0, 0, LV_ANIM_ON);
}

static void tab_sched_clicked_cb(lv_event_t *e)
{
    (void)e;
    if (s_tileview == NULL) {
        return;
    }
    s_active_tile = 1;
    update_tab_buttons();
    lv_tileview_set_tile_by_index(s_tileview, 1, 0, LV_ANIM_ON);
}

static void tileview_changed_cb(lv_event_t *e)
{
    (void)e;
    if (s_tileview == NULL) {
        return;
    }
    lv_obj_t *act = lv_tileview_get_tile_active(s_tileview);
    s_active_tile = (act == s_tile_sched) ? 1 : 0;
    update_tab_buttons();
}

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
        ui_toast("正在校时，请稍候...");
    } else if (err != ESP_OK) {
        ui_toast("校时失败：%s", esp_err_to_name(err));
    } else {
        ui_toast("正在校时...");
    }
}

static void week_prev_cb(lv_event_t *e)
{
    (void)e;
    if (s_view_week > 1) {
        s_view_week--;
        refresh_schedule_view(true);
    }
}

static void week_next_cb(lv_event_t *e)
{
    (void)e;
    const int maxw = (s_sched_view.max_week >= 1 && s_sched_view.max_week <= 30)
                         ? (int)s_sched_view.max_week : 20;
    if (s_view_week < maxw) {
        s_view_week++;
        refresh_schedule_view(true);
    }
}

static void week_jump_cur_cb(lv_event_t *e)
{
    (void)e;
    const int cw = schedule_current_week();
    if (cw <= 0) {
        ui_toast(calendar_time_synced() ? "尚未设置开学日期" : "时间未同步，无法定位本周");
        return;
    }
    const int maxw = (s_sched_view.max_week >= 1 && s_sched_view.max_week <= 30)
                         ? (int)s_sched_view.max_week : 20;
    s_view_week = (cw > maxw) ? maxw : cw;
    refresh_schedule_view(true);
}

static void mode_week_cb(lv_event_t *e)
{
    (void)e;
    if (!s_today_mode) {
        return;
    }
    s_today_mode = false;
    refresh_schedule_view(true);
}

static void mode_day_cb(lv_event_t *e)
{
    (void)e;
    if (s_today_mode) {
        return;
    }
    s_today_mode = true;
    if (!s_view_day_inited) {
        s_view_day = today_wday_1_7();
        s_view_day_inited = true;
    }
    refresh_schedule_view(true);
}

static void day_pill_clicked_cb(lv_event_t *e)
{
    const uint8_t d = (uint8_t)(intptr_t)lv_event_get_user_data(e);
    if (d < 1 || d > 7 || d == s_view_day) {
        return;
    }
    s_view_day = d;
    s_view_day_inited = true;
    rebuild_today_list();
}

static esp_err_t calendar_on_sync_result(int32_t event_id, void *data)
{
    (void)event_id;
    const esp_err_t err = (data != NULL) ? *(const esp_err_t *)data : ESP_FAIL;
    ui_toast(err == ESP_OK ? "校时成功" : "校时失败：%s", esp_err_to_name(err));
    if (err == ESP_OK) {
        refresh_clock();
        refresh_schedule_view(true);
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
        update_header_summary();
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

    if (!was_valid || time_changed || date_changed) {
        update_header_summary();
        refresh_schedule_view(false);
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

    lv_obj_add_event_cb(btn, cb, LV_EVENT_SHORT_CLICKED, NULL);
    return btn;
}

/* ------------------------------------------------------------------------ */
/* Dynamic content lifecycle                                                 */
/* ------------------------------------------------------------------------ */

static void content_destroy(void)
{
    sched_detail_close();
    if (s_today_list != NULL) {
        lv_obj_clean(s_today_list);
    }
    s_rendered_sched_ver = 0;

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
    lv_obj_set_style_pad_top(s_grid, 4, 0);
    lv_obj_set_style_pad_row(s_grid, 3, 0);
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
        lv_obj_set_style_radius(btn, 10, 0);
        lv_obj_set_style_pad_ver(btn, 2, 0);
        lv_obj_set_style_bg_color(btn, UI_COLOR_PRIMARY, 0);
        lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(btn, 0, 0);
        lv_obj_set_style_border_opa(btn, LV_OPA_COVER, 0);
        lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_event_cb(btn, day_clicked_cb, LV_EVENT_SHORT_CLICKED,
                            (void *)(intptr_t)(i + 1));

        lv_obj_t *label = lv_label_create(btn);
        if (label == NULL) {
            content_destroy();
            return false;
        }
        cell->label = label;
        lv_obj_set_style_text_font(label, ui_font(UI_FONT_BODY), 0);
        lv_obj_set_style_text_color(label, UI_COLOR_TEXT, 0);
        lv_obj_align(label, LV_ALIGN_CENTER, 0, -3);

        lv_obj_t *dot = lv_obj_create(btn);
        if (dot == NULL) {
            content_destroy();
            return false;
        }
        cell->dot = dot;
        lv_obj_remove_style_all(dot);
        lv_obj_set_size(dot, 5, 5);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_TRANSP, 0);
        lv_obj_remove_flag(dot, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(dot, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_align(dot, LV_ALIGN_BOTTOM_MID, 0, -2);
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
    lv_obj_set_style_pad_ver(s_detail, 10, 0);
    lv_obj_set_style_pad_row(s_detail, 5, 0);
    lv_obj_set_flex_flow(s_detail, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(s_detail, LV_OBJ_FLAG_SCROLLABLE);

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

    s_detail_list = lv_obj_create(s_detail);
    lv_obj_remove_style_all(s_detail_list);
    lv_obj_set_width(s_detail_list, LV_PCT(100));
    lv_obj_set_flex_grow(s_detail_list, 1);
    lv_obj_set_flex_flow(s_detail_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_detail_list, 4, 0);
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
/* Tile builders                                                             */
/* ------------------------------------------------------------------------ */

static esp_err_t build_tile_calendar(lv_obj_t *tile)
{
    lv_obj_t *split = lv_obj_create(tile);
    if (split == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(split);
    lv_obj_set_size(split, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_flow(split, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(split, 12, 0);
    lv_obj_remove_flag(split, LV_OBJ_FLAG_SCROLLABLE);

    /* Left Bento Card: Month Switcher + Calendar Grid */
    s_left_card = lv_obj_create(split);
    if (s_left_card == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(s_left_card);
    lv_obj_set_flex_grow(s_left_card, 1);
    lv_obj_set_height(s_left_card, LV_PCT(100));
    page_style_surface(s_left_card, UI_CARD_RADIUS);
    lv_obj_set_style_pad_hor(s_left_card, 12, 0);
    lv_obj_set_style_pad_ver(s_left_card, 10, 0);
    lv_obj_set_style_pad_row(s_left_card, 4, 0);
    lv_obj_set_flex_flow(s_left_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(s_left_card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *month_bar = lv_obj_create(s_left_card);
    lv_obj_remove_style_all(month_bar);
    lv_obj_set_width(month_bar, LV_PCT(100));
    lv_obj_set_height(month_bar, 38);
    lv_obj_set_flex_flow(month_bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(month_bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(month_bar, 8, 0);
    lv_obj_remove_flag(month_bar, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *prev_btn = lv_button_create(month_bar);
    lv_obj_set_size(prev_btn, 44, 38);
    page_style_button(prev_btn, UI_COLOR_SURFACE_ALT, UI_COLOR_TEXT, true);
    lv_obj_t *prev_lbl = lv_label_create(prev_btn);
    lv_label_set_text(prev_lbl, LV_SYMBOL_LEFT);
    lv_obj_set_style_text_font(prev_lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_center(prev_lbl);
    lv_obj_add_event_cb(prev_btn, prev_clicked_cb, LV_EVENT_SHORT_CLICKED, NULL);

    s_month_title = lv_label_create(month_bar);
    lv_obj_set_flex_grow(s_month_title, 1);
    lv_obj_set_style_text_align(s_month_title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_month_title, ui_font(UI_FONT_TITLE), 0);
    lv_obj_set_style_text_color(s_month_title, UI_COLOR_TEXT, 0);
    lv_label_set_text(s_month_title, "");

    lv_obj_t *next_btn = lv_button_create(month_bar);
    lv_obj_set_size(next_btn, 44, 38);
    page_style_button(next_btn, UI_COLOR_SURFACE_ALT, UI_COLOR_TEXT, true);
    lv_obj_t *next_lbl = lv_label_create(next_btn);
    lv_label_set_text(next_lbl, LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_font(next_lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_center(next_lbl);
    lv_obj_add_event_cb(next_btn, next_clicked_cb, LV_EVENT_SHORT_CLICKED, NULL);

    /* Right Bento Column: Live Clock Card + Selected-Day Agenda */
    s_right_col = lv_obj_create(split);
    if (s_right_col == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(s_right_col);
    lv_obj_set_width(s_right_col, 286);
    lv_obj_set_height(s_right_col, LV_PCT(100));
    lv_obj_set_flex_flow(s_right_col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_right_col, 10, 0);
    lv_obj_remove_flag(s_right_col, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *clock_card = lv_obj_create(s_right_col);
    lv_obj_remove_style_all(clock_card);
    lv_obj_set_width(clock_card, LV_PCT(100));
    lv_obj_set_height(clock_card, LV_SIZE_CONTENT);
    page_style_surface(clock_card, UI_CARD_RADIUS);
    lv_obj_set_style_pad_hor(clock_card, 14, 0);
    lv_obj_set_style_pad_ver(clock_card, 10, 0);
    lv_obj_set_style_pad_row(clock_card, 4, 0);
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
    lv_obj_set_style_pad_top(act_row, 2, 0);
    lv_obj_set_style_pad_column(act_row, 8, 0);
    lv_obj_set_flex_flow(act_row, LV_FLEX_FLOW_ROW);
    lv_obj_remove_flag(act_row, LV_OBJ_FLAG_SCROLLABLE);

    (void)pill_btn_create(act_row, "回到今天", UI_COLOR_SURFACE_ALT, UI_COLOR_TEXT,
                          today_clicked_cb);
    (void)pill_btn_create(act_row, "校时", UI_COLOR_PRIMARY, UI_COLOR_ON_PRIMARY,
                          refresh_clicked_cb);

    return ESP_OK;
}

static esp_err_t build_tile_schedule(lv_obj_t *tile)
{
    lv_obj_t *card = lv_obj_create(tile);
    if (card == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, LV_PCT(100), LV_PCT(100));
    page_style_surface(card, UI_CARD_RADIUS);
    lv_obj_set_style_pad_hor(card, 11, 0);
    lv_obj_set_style_pad_ver(card, 9, 0);
    lv_obj_set_style_pad_row(card, 6, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    /* 1. Schedule control bar (36 px) */
    lv_obj_t *bar = lv_obj_create(card);
    lv_obj_remove_style_all(bar);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, 36);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(bar, 8, 0);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);

    s_sched_term = lv_label_create(bar);
    lv_label_set_text(s_sched_term, "课程表");
    lv_obj_set_style_max_width(s_sched_term, 150, 0);
    lv_label_set_long_mode(s_sched_term, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(s_sched_term, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(s_sched_term, UI_COLOR_TEXT, 0);

    /* Week stepper: [<] [第 X 周] [>] */
    lv_obj_t *wprev = lv_button_create(bar);
    lv_obj_remove_style_all(wprev);
    lv_obj_set_size(wprev, 30, 30);
    page_style_button(wprev, UI_COLOR_PILL_BG, UI_COLOR_TEXT_SUB, true);
    lv_obj_t *wprev_l = lv_label_create(wprev);
    lv_label_set_text(wprev_l, LV_SYMBOL_LEFT);
    lv_obj_set_style_text_font(wprev_l, ui_font(UI_FONT_SMALL), 0);
    lv_obj_center(wprev_l);
    lv_obj_add_event_cb(wprev, week_prev_cb, LV_EVENT_SHORT_CLICKED, NULL);

    s_week_btn = lv_button_create(bar);
    lv_obj_remove_style_all(s_week_btn);
    lv_obj_set_size(s_week_btn, LV_SIZE_CONTENT, 30);
    lv_obj_set_style_bg_color(s_week_btn, UI_COLOR_PILL_BG, 0);
    lv_obj_set_style_bg_opa(s_week_btn, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_week_btn, 1, 0);
    lv_obj_set_style_border_color(s_week_btn, UI_COLOR_BORDER_STRONG, 0);
    lv_obj_set_style_border_opa(s_week_btn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_week_btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(s_week_btn, 12, 0);
    s_week_btn_lbl = lv_label_create(s_week_btn);
    lv_label_set_text(s_week_btn_lbl, "第 1 周");
    lv_obj_set_style_text_font(s_week_btn_lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_week_btn_lbl, UI_COLOR_TEXT, 0);
    lv_obj_center(s_week_btn_lbl);
    lv_obj_add_event_cb(s_week_btn, week_jump_cur_cb, LV_EVENT_SHORT_CLICKED, NULL);

    lv_obj_t *wnext = lv_button_create(bar);
    lv_obj_remove_style_all(wnext);
    lv_obj_set_size(wnext, 30, 30);
    page_style_button(wnext, UI_COLOR_PILL_BG, UI_COLOR_TEXT_SUB, true);
    lv_obj_t *wnext_l = lv_label_create(wnext);
    lv_label_set_text(wnext_l, LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_font(wnext_l, ui_font(UI_FONT_SMALL), 0);
    lv_obj_center(wnext_l);
    lv_obj_add_event_cb(wnext, week_next_cb, LV_EVENT_SHORT_CLICKED, NULL);

    lv_obj_t *sp = lv_obj_create(bar);
    lv_obj_remove_style_all(sp);
    lv_obj_set_size(sp, 1, 1);
    lv_obj_set_flex_grow(sp, 1);

    /* View mode toggle: [ 周览 | 今日 ] */
    lv_obj_t *mbox = lv_obj_create(bar);
    lv_obj_remove_style_all(mbox);
    lv_obj_set_size(mbox, LV_SIZE_CONTENT, 32);
    lv_obj_set_style_bg_color(mbox, UI_COLOR_PILL_BG, 0);
    lv_obj_set_style_bg_opa(mbox, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(mbox, 1, 0);
    lv_obj_set_style_border_color(mbox, UI_COLOR_BORDER, 0);
    lv_obj_set_style_border_opa(mbox, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(mbox, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(mbox, 3, 0);
    lv_obj_set_style_pad_column(mbox, 3, 0);
    lv_obj_set_flex_flow(mbox, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(mbox, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(mbox, LV_OBJ_FLAG_SCROLLABLE);

    s_btn_mode_week = lv_button_create(mbox);
    lv_obj_remove_style_all(s_btn_mode_week);
    lv_obj_set_size(s_btn_mode_week, LV_SIZE_CONTENT, 24);
    lv_obj_set_style_radius(s_btn_mode_week, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(s_btn_mode_week, 10, 0);
    lv_obj_t *mw_lbl = lv_label_create(s_btn_mode_week);
    lv_label_set_text(mw_lbl, "周览");
    lv_obj_set_style_text_font(mw_lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_center(mw_lbl);
    lv_obj_add_event_cb(s_btn_mode_week, mode_week_cb, LV_EVENT_SHORT_CLICKED, NULL);

    s_btn_mode_day = lv_button_create(mbox);
    lv_obj_remove_style_all(s_btn_mode_day);
    lv_obj_set_size(s_btn_mode_day, LV_SIZE_CONTENT, 24);
    lv_obj_set_style_radius(s_btn_mode_day, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(s_btn_mode_day, 10, 0);
    lv_obj_t *md_lbl = lv_label_create(s_btn_mode_day);
    lv_label_set_text(md_lbl, "今日");
    lv_obj_set_style_text_font(md_lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_center(md_lbl);
    lv_obj_add_event_cb(s_btn_mode_day, mode_day_cb, LV_EVENT_SHORT_CLICKED, NULL);

    lv_obj_t *hint = lv_label_create(bar);
    lv_label_set_text(hint, "‹ 右滑看月历");
    lv_obj_set_style_text_font(hint, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(hint, UI_COLOR_TEXT_MUTED, 0);

    /* 2A. Weekly Grid (single custom-drawn lv_obj_t, 748x294) */
    s_sched_grid = lv_obj_create(card);
    if (s_sched_grid == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(s_sched_grid);
    lv_obj_set_size(s_sched_grid, SCHED_OBJ_W, SCHED_OBJ_H);
    lv_obj_remove_flag(s_sched_grid, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_sched_grid, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_sched_grid, sched_grid_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(s_sched_grid, sched_grid_clicked_cb, LV_EVENT_SHORT_CLICKED, NULL);

    /* 2B. Today Timeline Container (748x294, hidden by default) */
    s_sched_today_box = lv_obj_create(card);
    if (s_sched_today_box == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(s_sched_today_box);
    lv_obj_set_size(s_sched_today_box, SCHED_OBJ_W, SCHED_OBJ_H);
    lv_obj_set_flex_flow(s_sched_today_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_sched_today_box, 8, 0);
    lv_obj_remove_flag(s_sched_today_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_sched_today_box, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *day_bar = lv_obj_create(s_sched_today_box);
    lv_obj_remove_style_all(day_bar);
    lv_obj_set_width(day_bar, LV_PCT(100));
    lv_obj_set_height(day_bar, 32);
    lv_obj_set_flex_flow(day_bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(day_bar, 8, 0);
    lv_obj_remove_flag(day_bar, LV_OBJ_FLAG_SCROLLABLE);

    for (int d = 0; d < 7; d++) {
        lv_obj_t *btn = lv_button_create(day_bar);
        lv_obj_remove_style_all(btn);
        lv_obj_set_flex_grow(btn, 1);
        lv_obj_set_height(btn, 32);
        lv_obj_set_style_radius(btn, LV_RADIUS_CIRCLE, 0);
        lv_obj_t *lbl = lv_label_create(btn);
        lv_label_set_text(lbl, s_day_short[d]);
        lv_obj_set_style_text_font(lbl, ui_font(UI_FONT_SMALL), 0);
        lv_obj_center(lbl);
        lv_obj_add_event_cb(btn, day_pill_clicked_cb, LV_EVENT_SHORT_CLICKED,
                            (void *)(intptr_t)(d + 1));
        s_day_pills[d] = btn;
    }

    s_today_list = lv_obj_create(s_sched_today_box);
    if (s_today_list == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(s_today_list);
    lv_obj_set_width(s_today_list, LV_PCT(100));
    lv_obj_set_flex_grow(s_today_list, 1);
    lv_obj_set_flex_flow(s_today_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_today_list, 6, 0);
    lv_obj_set_style_pad_right(s_today_list, 4, 0);
    lv_obj_set_scroll_dir(s_today_list, LV_DIR_VER);
    lv_obj_add_flag(s_today_list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_today_list, LV_OBJ_FLAG_SCROLL_CHAIN_HOR);

    return ESP_OK;
}

/* ------------------------------------------------------------------------ */
/* Page lifecycle                                                            */
/* ------------------------------------------------------------------------ */

static esp_err_t calendar_create(lv_obj_t *parent)
{
    lv_obj_remove_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_row(parent, 8, 0);

    /* ---- 1. Unified Header (44 px) ---- */
    lv_obj_t *header = lv_obj_create(parent);
    if (header == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(header);
    lv_obj_set_width(header, LV_PCT(100));
    lv_obj_set_height(header, UI_TOUCH_MIN);
    lv_obj_set_flex_flow(header, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(header, 10, 0);
    lv_obj_remove_flag(header, LV_OBJ_FLAG_SCROLLABLE);

    (void)page_back_button_create(header);

    lv_obj_t *tab_box = lv_obj_create(header);
    if (tab_box == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(tab_box);
    lv_obj_set_size(tab_box, LV_SIZE_CONTENT, 38);
    lv_obj_set_style_bg_color(tab_box, UI_COLOR_PILL_BG, 0);
    lv_obj_set_style_bg_opa(tab_box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(tab_box, 1, 0);
    lv_obj_set_style_border_color(tab_box, UI_COLOR_BORDER, 0);
    lv_obj_set_style_border_opa(tab_box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(tab_box, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(tab_box, 3, 0);
    lv_obj_set_style_pad_column(tab_box, 3, 0);
    lv_obj_set_flex_flow(tab_box, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(tab_box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(tab_box, LV_OBJ_FLAG_SCROLLABLE);

    s_tab_cal = lv_button_create(tab_box);
    lv_obj_remove_style_all(s_tab_cal);
    lv_obj_set_size(s_tab_cal, LV_SIZE_CONTENT, 30);
    lv_obj_set_style_radius(s_tab_cal, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(s_tab_cal, 14, 0);
    lv_obj_t *tc_lbl = lv_label_create(s_tab_cal);
    lv_label_set_text(tc_lbl, "月历");
    lv_obj_set_style_text_font(tc_lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_center(tc_lbl);
    lv_obj_add_event_cb(s_tab_cal, tab_cal_clicked_cb, LV_EVENT_CLICKED, NULL);

    s_tab_sched = lv_button_create(tab_box);
    lv_obj_remove_style_all(s_tab_sched);
    lv_obj_set_size(s_tab_sched, LV_SIZE_CONTENT, 30);
    lv_obj_set_style_radius(s_tab_sched, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(s_tab_sched, 14, 0);
    lv_obj_t *ts_lbl = lv_label_create(s_tab_sched);
    lv_label_set_text(ts_lbl, "课表");
    lv_obj_set_style_text_font(ts_lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_center(ts_lbl);
    lv_obj_add_event_cb(s_tab_sched, tab_sched_clicked_cb, LV_EVENT_CLICKED, NULL);

    s_hdr_summary = lv_label_create(header);
    lv_label_set_text(s_hdr_summary, "未校时");
    lv_obj_set_flex_grow(s_hdr_summary, 1);
    lv_label_set_long_mode(s_hdr_summary, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(s_hdr_summary, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_hdr_summary, UI_COLOR_TEXT_MUTED, 0);
    lv_obj_set_style_text_align(s_hdr_summary, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_pad_right(s_hdr_summary, 4, 0);

    /* ---- 2. Horizontal-Swipe Dual-Tile Container (772x356 px) ---- */
    s_tileview = lv_tileview_create(parent);
    if (s_tileview == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_set_width(s_tileview, LV_PCT(100));
    lv_obj_set_flex_grow(s_tileview, 1);
    lv_obj_set_style_bg_opa(s_tileview, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_tileview, 0, 0);
    lv_obj_set_style_pad_all(s_tileview, 0, 0);
    lv_obj_set_scrollbar_mode(s_tileview, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(s_tileview, tileview_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);

    s_tile_cal = lv_tileview_add_tile(s_tileview, 0, 0, LV_DIR_RIGHT);
    s_tile_sched = lv_tileview_add_tile(s_tileview, 1, 0, LV_DIR_LEFT);
    if (s_tile_cal == NULL || s_tile_sched == NULL) {
        return ESP_ERR_NO_MEM;
    }

    lv_obj_set_style_bg_opa(s_tile_cal, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_tile_cal, 0, 0);
    lv_obj_set_style_pad_all(s_tile_cal, 0, 0);
    lv_obj_remove_flag(s_tile_cal, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_set_style_bg_opa(s_tile_sched, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_tile_sched, 0, 0);
    lv_obj_set_style_pad_all(s_tile_sched, 0, 0);
    lv_obj_remove_flag(s_tile_sched, LV_OBJ_FLAG_SCROLLABLE);

    esp_err_t err = build_tile_calendar(s_tile_cal);
    if (err != ESP_OK) {
        return err;
    }
    err = build_tile_schedule(s_tile_sched);
    if (err != ESP_OK) {
        return err;
    }

    if (!content_create()) {
        return ESP_ERR_NO_MEM;
    }

    (void)ui_event_bind(CALENDAR_EVENT, CALENDAR_EVENT_TIME_SYNCED, UI_PAGE_CALENDAR, 0);
    (void)ui_event_bind(CALENDAR_EVENT, CALENDAR_EVENT_TIMEZONE_CHANGED, UI_PAGE_CALENDAR, 0);
    (void)ui_event_bind(TODO_EVENT, TODO_EVENT_LIST_CHANGED, UI_PAGE_CALENDAR, 0);
    (void)ui_event_bind(SCHEDULE_EVENT, SCHEDULE_EVENT_CHANGED, UI_PAGE_CALENDAR, 0);
    (void)ui_event_subscribe(CALENDAR_EVENT, CALENDAR_EVENT_SYNC_RESULT,
                             sizeof(esp_err_t), calendar_on_sync_result);

    if (!s_have_date) {
        s_year = 2026;
        s_month = 1;
    }
    s_selected_day = 0;

    lv_tileview_set_tile_by_index(s_tileview, s_active_tile, 0, LV_ANIM_OFF);
    update_tab_buttons();
    repaint_page();
    refresh_clock();
    refresh_schedule_view(true);

    SYS_LOGD(TAG, "calendar + schedule dual-tile page built");
    return ESP_OK;
}

static esp_err_t calendar_on_show(void)
{
    if (!content_create()) {
        SYS_LOGE(TAG, "cannot rebuild the calendar grid");
        return ESP_ERR_NO_MEM;
    }
    if (s_tileview != NULL) {
        lv_tileview_set_tile_by_index(s_tileview, s_active_tile, 0, LV_ANIM_OFF);
        update_tab_buttons();
    }
    refresh_clock();
    repaint_page();
    refresh_schedule_view(true);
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
        s_rendered_sched_ver = 0;
    }

    refresh_clock();

    if (page_paint_stale()) {
        repaint_page();
    }
    refresh_schedule_view(false);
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
