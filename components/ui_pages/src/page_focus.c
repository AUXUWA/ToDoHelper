/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file page_focus.c
 * @brief Minimal dark-gallery Pomodoro / Focus Timer Bento page (UI_PAGE_FOCUS).
 */

#include <stdio.h>
#include <string.h>

#include "focus_service.h"
#include "pages_internal.h"

static lv_obj_t *s_arc;
static lv_obj_t *s_time_lbl;
static lv_obj_t *s_phase_lbl;
static lv_obj_t *s_task_lbl;
static lv_obj_t *s_stats_pill;
static lv_obj_t *s_primary_btn;
static lv_obj_t *s_primary_lbl;
static lv_obj_t *s_preset_btn[3];
static uint32_t s_selected_min = 25;

static const uint32_t s_presets[3] = { 15, 25, 45 };

/**
 * What is currently on screen.
 *
 * The 1 Hz FOCUS_EVENT_TICK used to rewrite the time, phase, task, arc, stats,
 * primary button and all three preset buttons every second - seven widget
 * writes (and three style rebuilds) per second while a session runs. Only the
 * time label and the arc really change at 1 Hz; everything else is compared
 * against this snapshot first (R06).
 */
typedef struct {
    bool valid;
    uint32_t remaining_sec;
    uint32_t total_sec;
    focus_state_t state;
    focus_phase_t phase;
    uint32_t today_sessions;
    uint32_t today_minutes;
    uint32_t selected_min;
    char label[FOCUS_LABEL_MAX];
} focus_fingerprint_t;

static focus_fingerprint_t s_fp;

static void focus_refresh(void)
{
    focus_snapshot_t snap;
    if (focus_get_snapshot(&snap) != ESP_OK) {
        return;
    }

    const focus_fingerprint_t prev = s_fp;
    const bool first = !prev.valid;
    const char *task = snap.label[0] ? snap.label : "专注时光";

    const bool time_changed = first || prev.remaining_sec != snap.remaining_sec;
    const bool phase_changed = first || prev.phase != snap.phase;
    const bool state_changed = first || prev.state != snap.state;
    const bool task_changed = first || strcmp(prev.label, task) != 0;
    const bool stats_changed = first || prev.today_sessions != snap.today_sessions ||
                               prev.today_minutes != snap.today_minutes;
    const bool arc_changed = first || prev.remaining_sec != snap.remaining_sec ||
                             prev.total_sec != snap.total_sec;
    const bool presets_changed = first || prev.state != snap.state ||
                                 prev.selected_min != s_selected_min;

    s_fp.valid = true;
    s_fp.remaining_sec = snap.remaining_sec;
    s_fp.total_sec = snap.total_sec;
    s_fp.state = snap.state;
    s_fp.phase = snap.phase;
    s_fp.today_sessions = snap.today_sessions;
    s_fp.today_minutes = snap.today_minutes;
    s_fp.selected_min = s_selected_min;
    strlcpy(s_fp.label, task, sizeof(s_fp.label));

    /* The only 1 Hz write: the countdown itself. */
    if (time_changed && s_time_lbl != NULL) {
        lv_label_set_text_fmt(s_time_lbl, "%02u:%02u",
                              (unsigned)(snap.remaining_sec / 60u),
                              (unsigned)(snap.remaining_sec % 60u));
    }

    if ((state_changed || phase_changed) && s_phase_lbl != NULL) {
        const char *pt = (snap.phase == FOCUS_PHASE_BREAK) ? "短休息" : "专注中";
        if (snap.state == FOCUS_STATE_IDLE) {
            pt = (snap.phase == FOCUS_PHASE_BREAK) ? "准备休息" : "准备专注";
        } else if (snap.state == FOCUS_STATE_PAUSED) {
            pt = "已暂停";
        }
        lv_label_set_text(s_phase_lbl, pt);
        lv_obj_set_style_text_color(
            s_phase_lbl,
            (snap.phase == FOCUS_PHASE_BREAK) ? UI_COLOR_SUCCESS : UI_COLOR_TEXT_SUB, 0);
    }

    if (task_changed && s_task_lbl != NULL) {
        lv_label_set_text(s_task_lbl, task);
    }

    if (arc_changed && s_arc != NULL) {
        const uint32_t total = (snap.total_sec > 0) ? snap.total_sec : 1;
        const int32_t pct = (int32_t)((snap.remaining_sec * 1000u) / total);
        lv_arc_set_value(s_arc, pct);
        if (phase_changed) {
            lv_obj_set_style_arc_color(
                s_arc,
                (snap.phase == FOCUS_PHASE_BREAK) ? UI_COLOR_SUCCESS : UI_COLOR_PRIMARY,
                LV_PART_INDICATOR);
        }
    }

    if (stats_changed && s_stats_pill != NULL) {
        lv_label_set_text_fmt(s_stats_pill, "今日 %u 番茄 · %u 分钟",
                              (unsigned)snap.today_sessions, (unsigned)snap.today_minutes);
    }

    if ((state_changed || phase_changed) && s_primary_lbl != NULL) {
        if (snap.state == FOCUS_STATE_RUNNING) {
            lv_label_set_text(s_primary_lbl, "暂停专注");
        } else if (snap.state == FOCUS_STATE_PAUSED) {
            lv_label_set_text(s_primary_lbl, "继续专注");
        } else {
            lv_label_set_text(s_primary_lbl,
                              (snap.phase == FOCUS_PHASE_BREAK) ? "开始休息" : "开始专注");
        }
    }

    /* Style rebuild is expensive: only when the selected preset or the
     * idle/running mode actually changed, never on a tick. */
    if (presets_changed) {
        for (int i = 0; i < 3; i++) {
            if (s_preset_btn[i] == NULL) {
                continue;
            }
            const bool sel = (snap.state == FOCUS_STATE_IDLE && s_presets[i] == s_selected_min);
            page_style_button(s_preset_btn[i],
                              sel ? UI_COLOR_PRIMARY : UI_COLOR_SURFACE_ALT,
                              sel ? UI_COLOR_ON_PRIMARY : UI_COLOR_TEXT_SUB,
                              true);
            lv_obj_t *lbl = lv_obj_get_child(s_preset_btn[i], 0);
            if (lbl != NULL) {
                lv_obj_set_style_text_color(lbl, sel ? UI_COLOR_ON_PRIMARY : UI_COLOR_TEXT_SUB, 0);
            }
        }
    }
}

static void primary_clicked_cb(lv_event_t *e)
{
    (void)e;
    focus_snapshot_t snap;
    if (focus_get_snapshot(&snap) != ESP_OK) {
        return;
    }
    if (snap.state == FOCUS_STATE_IDLE) {
        const uint32_t mins = (snap.phase == FOCUS_PHASE_BREAK) ? snap.break_min : s_selected_min;
        (void)focus_start(mins, snap.phase, snap.todo_id, snap.label);
    } else {
        (void)focus_pause_toggle();
    }
    focus_refresh();
}

static void skip_clicked_cb(lv_event_t *e)
{
    (void)e;
    (void)focus_skip();
    focus_refresh();
}

static void stop_clicked_cb(lv_event_t *e)
{
    (void)e;
    (void)focus_stop();
    focus_refresh();
}

static void preset_clicked_cb(lv_event_t *e)
{
    const uint32_t mins = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    s_selected_min = mins;
    focus_snapshot_t snap;
    if (focus_get_snapshot(&snap) == ESP_OK && snap.state == FOCUS_STATE_IDLE) {
        (void)focus_set_defaults(mins, snap.break_min);
    }
    focus_refresh();
}

static void eyes_clicked_cb(lv_event_t *e)
{
    (void)e;
    (void)sys_events_post(SYS_EVENT_IDLE_TIMEOUT, NULL, 0);
}

static esp_err_t focus_create(lv_obj_t *parent)
{
    lv_obj_remove_flag(parent, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *hdr = page_header_create(parent, "番茄专注");
    if (hdr != NULL) {
        s_stats_pill = lv_label_create(hdr);
        lv_obj_set_style_text_font(s_stats_pill, ui_font(UI_FONT_SMALL), 0);
        lv_obj_set_style_text_color(s_stats_pill, UI_COLOR_TEXT_SUB, 0);
        lv_label_set_text(s_stats_pill, "今日 0 番茄 · 0 分钟");
    }

    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_flex_grow(row, 1);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, 14, 0);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    /* Left Bento: Circular ring timer */
    lv_obj_t *ring_card = lv_obj_create(row);
    lv_obj_remove_style_all(ring_card);
    lv_obj_set_flex_grow(ring_card, 11);
    lv_obj_set_height(ring_card, LV_PCT(100));
    page_style_surface(ring_card, UI_CARD_RADIUS);
    lv_obj_set_style_pad_all(ring_card, 16, 0);
    lv_obj_remove_flag(ring_card, LV_OBJ_FLAG_SCROLLABLE);

    s_arc = lv_arc_create(ring_card);
    lv_obj_set_size(s_arc, 232, 232);
    lv_arc_set_rotation(s_arc, 270);
    lv_arc_set_bg_angles(s_arc, 0, 360);
    lv_arc_set_range(s_arc, 0, 1000);
    lv_arc_set_value(s_arc, 1000);
    lv_obj_remove_style(s_arc, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(s_arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(s_arc, 10, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_arc, UI_COLOR_BORDER, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_arc, 10, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_arc, UI_COLOR_PRIMARY, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(s_arc, true, LV_PART_INDICATOR);
    lv_obj_align(s_arc, LV_ALIGN_CENTER, 0, -12);

    lv_obj_t *center_box = lv_obj_create(ring_card);
    lv_obj_remove_style_all(center_box);
    lv_obj_set_size(center_box, 200, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(center_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(center_box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(center_box, 4, 0);
    lv_obj_remove_flag(center_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_align(center_box, LV_ALIGN_CENTER, 0, -12);

    s_phase_lbl = lv_label_create(center_box);
    lv_obj_set_style_text_font(s_phase_lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_phase_lbl, UI_COLOR_TEXT_SUB, 0);
    lv_label_set_text(s_phase_lbl, "准备专注");

    s_time_lbl = lv_label_create(center_box);
    lv_obj_set_style_text_font(s_time_lbl, ui_font(UI_FONT_HUGE), 0);
    lv_obj_set_style_text_color(s_time_lbl, UI_COLOR_TEXT, 0);
    lv_label_set_text(s_time_lbl, "25:00");

    s_task_lbl = lv_label_create(ring_card);
    lv_obj_set_width(s_task_lbl, LV_PCT(90));
    lv_label_set_long_mode(s_task_lbl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_align(s_task_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_task_lbl, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(s_task_lbl, UI_COLOR_TEXT_SUB, 0);
    lv_label_set_text(s_task_lbl, "专注时光");
    lv_obj_align(s_task_lbl, LV_ALIGN_BOTTOM_MID, 0, -4);

    /* Right Bento: Controls */
    lv_obj_t *ctrl = lv_obj_create(row);
    lv_obj_remove_style_all(ctrl);
    lv_obj_set_flex_grow(ctrl, 10);
    lv_obj_set_height(ctrl, LV_PCT(100));
    lv_obj_set_flex_flow(ctrl, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(ctrl, 12, 0);
    lv_obj_remove_flag(ctrl, LV_OBJ_FLAG_SCROLLABLE);

    /* Presets card */
    lv_obj_t *p_card = lv_obj_create(ctrl);
    lv_obj_remove_style_all(p_card);
    lv_obj_set_width(p_card, LV_PCT(100));
    lv_obj_set_height(p_card, LV_SIZE_CONTENT);
    page_style_surface(p_card, UI_CARD_RADIUS);
    lv_obj_set_style_pad_all(p_card, 14, 0);
    lv_obj_set_style_pad_row(p_card, 10, 0);
    lv_obj_set_flex_flow(p_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(p_card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *pl = lv_label_create(p_card);
    lv_label_set_text(pl, "专注时长预设");
    lv_obj_set_style_text_font(pl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(pl, UI_COLOR_TEXT_MUTED, 0);

    lv_obj_t *prow = lv_obj_create(p_card);
    lv_obj_remove_style_all(prow);
    lv_obj_set_width(prow, LV_PCT(100));
    lv_obj_set_height(prow, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(prow, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(prow, 8, 0);
    lv_obj_remove_flag(prow, LV_OBJ_FLAG_SCROLLABLE);

    for (int i = 0; i < 3; i++) {
        lv_obj_t *b = lv_button_create(prow);
        lv_obj_set_flex_grow(b, 1);
        lv_obj_set_height(b, UI_TOUCH_MIN);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text_fmt(l, "%u 分钟", (unsigned)s_presets[i]);
        lv_obj_set_style_text_font(l, ui_font(UI_FONT_SMALL), 0);
        lv_obj_center(l);
        lv_obj_add_event_cb(b, preset_clicked_cb, LV_EVENT_CLICKED,
                            (void *)(uintptr_t)s_presets[i]);
        s_preset_btn[i] = b;
    }

    /* Action buttons card */
    lv_obj_t *a_card = lv_obj_create(ctrl);
    lv_obj_remove_style_all(a_card);
    lv_obj_set_width(a_card, LV_PCT(100));
    lv_obj_set_flex_grow(a_card, 1);
    page_style_surface(a_card, UI_CARD_RADIUS);
    lv_obj_set_style_pad_all(a_card, 14, 0);
    lv_obj_set_style_pad_row(a_card, 10, 0);
    lv_obj_set_flex_flow(a_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(a_card, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);
    lv_obj_remove_flag(a_card, LV_OBJ_FLAG_SCROLLABLE);

    s_primary_btn = lv_button_create(a_card);
    lv_obj_set_width(s_primary_btn, LV_PCT(100));
    lv_obj_set_height(s_primary_btn, 52);
    page_style_button(s_primary_btn, UI_COLOR_PRIMARY, UI_COLOR_ON_PRIMARY, true);
    s_primary_lbl = lv_label_create(s_primary_btn);
    lv_label_set_text(s_primary_lbl, "开始专注");
    lv_obj_set_style_text_font(s_primary_lbl, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(s_primary_lbl, UI_COLOR_ON_PRIMARY, 0);
    lv_obj_center(s_primary_lbl);
    lv_obj_add_event_cb(s_primary_btn, primary_clicked_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *sec_row = lv_obj_create(a_card);
    lv_obj_remove_style_all(sec_row);
    lv_obj_set_width(sec_row, LV_PCT(100));
    lv_obj_set_height(sec_row, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(sec_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(sec_row, 8, 0);
    lv_obj_remove_flag(sec_row, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *skip_btn = lv_button_create(sec_row);
    lv_obj_set_flex_grow(skip_btn, 1);
    lv_obj_set_height(skip_btn, UI_TOUCH_MIN);
    page_style_button(skip_btn, UI_COLOR_SURFACE_ALT, UI_COLOR_TEXT, true);
    lv_obj_t *skip_lbl = lv_label_create(skip_btn);
    lv_label_set_text(skip_lbl, "跳过阶段");
    lv_obj_set_style_text_font(skip_lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(skip_lbl, UI_COLOR_TEXT, 0);
    lv_obj_center(skip_lbl);
    lv_obj_add_event_cb(skip_btn, skip_clicked_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *stop_btn = lv_button_create(sec_row);
    lv_obj_set_flex_grow(stop_btn, 1);
    lv_obj_set_height(stop_btn, UI_TOUCH_MIN);
    page_style_button(stop_btn, UI_COLOR_SURFACE_ALT, UI_COLOR_DANGER, true);
    lv_obj_t *stop_lbl = lv_label_create(stop_btn);
    lv_label_set_text(stop_lbl, "结束重置");
    lv_obj_set_style_text_font(stop_lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(stop_lbl, UI_COLOR_DANGER, 0);
    lv_obj_center(stop_lbl);
    lv_obj_add_event_cb(stop_btn, stop_clicked_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *eyes_btn = lv_button_create(a_card);
    lv_obj_set_width(eyes_btn, LV_PCT(100));
    lv_obj_set_height(eyes_btn, UI_TOUCH_MIN);
    page_style_button(eyes_btn, UI_COLOR_PILL_BG, UI_COLOR_TEXT_SUB, true);
    lv_obj_t *eyes_lbl = lv_label_create(eyes_btn);
    lv_label_set_text(eyes_lbl, "切到待机眼神陪伴（后台继续计时）");
    lv_obj_set_style_text_font(eyes_lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(eyes_lbl, UI_COLOR_TEXT_SUB, 0);
    lv_obj_center(eyes_lbl);
    lv_obj_add_event_cb(eyes_btn, eyes_clicked_cb, LV_EVENT_CLICKED, NULL);

    (void)ui_event_bind(FOCUS_EVENT, FOCUS_EVENT_CHANGED, UI_PAGE_FOCUS, 0);
    (void)ui_event_bind(FOCUS_EVENT, FOCUS_EVENT_TICK, UI_PAGE_FOCUS, 0);
    /* Fresh widgets: the first refresh has to write every field once. */
    s_fp.valid = false;
    focus_refresh();
    return ESP_OK;
}

static esp_err_t focus_on_show(void)
{
    /* The session kept running while another page was visible: invalidate so
     * every field is re-checked once on the frame the page appears. */
    s_fp.valid = false;
    focus_refresh();
    return ESP_OK;
}

static esp_err_t focus_on_event(int32_t event_id, void *data)
{
    (void)event_id;
    (void)data;
    focus_refresh();
    return ESP_OK;
}

const ui_page_t page_focus = {
    .id = UI_PAGE_FOCUS,
    .name = "focus",
    .create = focus_create,
    .on_show = focus_on_show,
    .on_event = focus_on_event,
};
