/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "ui_pages.h"

#include <stdio.h>
#include <string.h>

#include "focus_service.h"
#include "pages_internal.h"
#include "th_bsp.h"
#include "todo_manager.h"
#include "word_service.h"

/**
 * The page table.
 *
 * Order does not matter: ui_core indexes pages by ui_page_id_t, and the enum
 * order in ui_core.h is what must stay aligned with
 * docs/TODOHELPER_REQUIREMENTS.md 10.1.
 */
static const ui_page_t *const s_pages[] = {
    &page_splash,
    &page_home,
    &page_wifi,
    &page_todo,
    &page_todo_detail,
    &page_weather,
    &page_calendar,
    &page_word,
    &page_ai_chat,
    &page_settings,
    &page_focus,
    &page_site,
};

/* ------------------------------------------------------------------------ */
/* Global due-reminder & focus-completed modal alerts                        */
/* ------------------------------------------------------------------------ */

static lv_obj_t *s_alert_overlay;
static uint32_t s_alert_todo_id;

/*
 * Reminders deferred while the standby screen is up (R05).
 *
 * The alerts live on lv_layer_top(), which covers every page - including the
 * black idle face, where nobody would see them and they would survive the next
 * page switch. They are therefore stashed (one each) and shown when the device
 * wakes up; see page_change_hook().
 */
static bool s_pending_todo_valid;
static todo_reminder_t s_pending_todo;
static bool s_pending_focus_valid;
static focus_completed_t s_pending_focus;

/** Safe when no overlay was ever created (or it was already closed). */
static void alert_close(void)
{
    if (s_alert_overlay != NULL) {
        lv_obj_delete(s_alert_overlay);
        s_alert_overlay = NULL;
    }
    s_alert_todo_id = 0;
}

static void alert_dismiss_cb(lv_event_t *e)
{
    (void)e;
    (void)th_bsp_led_set(TH_BSP_LED_OFF);
    alert_close();
}

static void alert_done_todo_cb(lv_event_t *e)
{
    (void)e;
    const uint32_t id = s_alert_todo_id;
    alert_close();
    if (id > 0) {
        if (todo_set_done(id, true) == ESP_OK) {
            ui_toast("已完成待办 #%lu", (unsigned long)id);
        }
    }
}

static void alert_snooze_cb(lv_event_t *e)
{
    (void)e;
    const uint32_t id = s_alert_todo_id;
    alert_close();
    if (id > 0) {
        if (todo_snooze(id, 15) == ESP_OK) {
            ui_toast("已延后 15 分钟提醒");
        }
    }
}

static void alert_start_break_cb(lv_event_t *e)
{
    (void)e;
    alert_close();
    (void)focus_start(0, FOCUS_PHASE_BREAK, 0, "短休息");
    (void)ui_page_switch(UI_PAGE_FOCUS);
}

static lv_obj_t *alert_card_begin(const char *eyebrow, const char *title, const char *body,
                                  lv_color_t accent)
{
    alert_close();

    lv_obj_t *ov = lv_obj_create(lv_layer_top());
    if (ov == NULL) {
        return NULL;
    }
    lv_obj_remove_style_all(ov);
    lv_obj_set_size(ov, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(ov, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(ov, LV_OPA_70, 0);
    lv_obj_add_flag(ov, LV_OBJ_FLAG_CLICKABLE);
    s_alert_overlay = ov;

    lv_obj_t *card = lv_obj_create(ov);
    lv_obj_remove_style_all(card);
    lv_obj_set_width(card, 480);
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    page_style_surface(card, UI_CARD_RADIUS + 2);
    lv_obj_set_style_border_color(card, accent, 0);
    lv_obj_set_style_pad_all(card, 22, 0);
    lv_obj_set_style_pad_row(card, 12, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_center(card);

    lv_obj_t *eb = lv_label_create(card);
    lv_label_set_text(eb, eyebrow);
    lv_obj_set_style_text_font(eb, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(eb, accent, 0);

    lv_obj_t *tl = lv_label_create(card);
    lv_label_set_text(tl, title);
    lv_obj_set_width(tl, LV_PCT(100));
    lv_label_set_long_mode(tl, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(tl, ui_font(UI_FONT_TITLE), 0);
    lv_obj_set_style_text_color(tl, UI_COLOR_TEXT, 0);

    if (body != NULL && body[0] != '\0') {
        lv_obj_t *bl = lv_label_create(card);
        lv_label_set_text(bl, body);
        lv_obj_set_width(bl, LV_PCT(100));
        lv_label_set_long_mode(bl, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_style_text_font(bl, ui_font(UI_FONT_BODY), 0);
        lv_obj_set_style_text_color(bl, UI_COLOR_TEXT_SUB, 0);
    }

    lv_obj_t *row = lv_obj_create(card);
    lv_obj_remove_style_all(row);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, 10, 0);
    lv_obj_set_style_pad_top(row, 6, 0);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    return row;
}

static void alert_add_btn(lv_obj_t *row, const char *text, lv_color_t bg, lv_color_t fg,
                          lv_event_cb_t cb)
{
    lv_obj_t *btn = lv_button_create(row);
    lv_obj_set_height(btn, UI_TOUCH_MIN);
    lv_obj_set_flex_grow(btn, 1);
    page_style_button(btn, bg, fg, true);
    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_font(lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(lbl, fg, 0);
    lv_obj_center(lbl);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, NULL);
}

/** Build the due-reminder card (LVGL task, page not in standby). */
static esp_err_t show_todo_alert(const todo_reminder_t *rem)
{
    lv_obj_t *row = alert_card_begin("待办到期提醒", rem->title,
                                     "任务已到设定时间，可直接勾选或延后。",
                                     UI_COLOR_WARNING);
    if (row == NULL) {
        return ESP_ERR_NO_MEM;
    }
    s_alert_todo_id = rem->id;
    alert_add_btn(row, "已完成", UI_COLOR_PRIMARY, UI_COLOR_ON_PRIMARY, alert_done_todo_cb);
    alert_add_btn(row, "延后 15 分", UI_COLOR_SURFACE_ALT, UI_COLOR_TEXT, alert_snooze_cb);
    alert_add_btn(row, "知道了", UI_COLOR_SURFACE_ALT, UI_COLOR_TEXT_SUB, alert_dismiss_cb);
    return ESP_OK;
}

/** Build the focus-completed card (LVGL task, page not in standby). */
static esp_err_t show_focus_alert(const focus_completed_t *done)
{
    char body[128];
    if (done->was_work) {
        snprintf(body, sizeof(body), "已完成 %u 分钟专注（%s），休息一下吧！",
                 (unsigned)done->minutes, done->label[0] ? done->label : "专注时光");
    } else {
        snprintf(body, sizeof(body), "短休息结束（%u 分钟），准备好继续专注了吗？",
                 (unsigned)done->minutes);
    }

    lv_obj_t *row = alert_card_begin(done->was_work ? "番茄专注完成" : "休息结束",
                                     done->was_work ? "太棒了，专注达成" : "回到工作节奏",
                                     body, UI_COLOR_SUCCESS);
    if (row == NULL) {
        return ESP_ERR_NO_MEM;
    }
    s_alert_todo_id = done->todo_id;
    if (done->was_work && done->todo_id > 0) {
        alert_add_btn(row, "勾完待办", UI_COLOR_PRIMARY, UI_COLOR_ON_PRIMARY, alert_done_todo_cb);
    }
    if (done->was_work) {
        alert_add_btn(row, "开始休息", UI_COLOR_SURFACE_ALT, UI_COLOR_TEXT, alert_start_break_cb);
    }
    alert_add_btn(row, "好的", done->was_work ? UI_COLOR_SURFACE_ALT : UI_COLOR_PRIMARY,
                  done->was_work ? UI_COLOR_TEXT_SUB : UI_COLOR_ON_PRIMARY, alert_dismiss_cb);
    return ESP_OK;
}

static esp_err_t on_todo_due_reminder(int32_t event_id, void *data)
{
    (void)event_id;
    const todo_reminder_t *rem = (const todo_reminder_t *)data;
    if (rem == NULL) {
        return ESP_OK;
    }
    if (ui_night_mode_is_quiet()) {
        ui_toast("待办到期：%s", rem->title);
        return ESP_OK;
    }

    /* Standby: stash it instead of drawing an overlay on the black screen. */
    if (ui_page_current() == UI_PAGE_IDLE_FACE) {
        s_pending_todo = *rem;
        s_pending_todo_valid = true;
        return ESP_OK;
    }

    return show_todo_alert(rem);
}

static esp_err_t on_focus_completed(int32_t event_id, void *data)
{
    (void)event_id;
    const focus_completed_t *done = (const focus_completed_t *)data;
    if (done == NULL) {
        return ESP_OK;
    }

    if (ui_page_current() == UI_PAGE_IDLE_FACE) {
        s_pending_focus = *done;
        s_pending_focus_valid = true;
        return ESP_OK;
    }

    return show_focus_alert(done);
}

static esp_err_t on_word_card_pushed(int32_t event_id, void *data)
{
    (void)event_id;
    (void)data;
    th_bsp_report_activity();
    (void)ui_page_switch(UI_PAGE_WORD);
    return ESP_OK;
}

/**
 * Page-boundary policy for the global alert overlays (R05).
 *
 * The overlay lives on lv_layer_top(), i.e. above *every* page. Two rules:
 *   1. any page switch closes it, so a reminder can never linger over the page
 *      the user just navigated to;
 *   2. reminders that arrived during standby were only stashed - replay them
 *      once when the device leaves UI_PAGE_IDLE_FACE. Only one card can exist,
 *      so a second pending item degrades to a toast.
 *
 * Called by ui_core from inside page_switch_locked() (LVGL lock held).
 */
static void page_change_hook(ui_page_id_t from, ui_page_id_t to)
{
    (void)to;
    alert_close();

    if (from != UI_PAGE_IDLE_FACE) {
        return;
    }

    if (s_pending_todo_valid) {
        s_pending_todo_valid = false;
        (void)show_todo_alert(&s_pending_todo);
    }
    if (s_pending_focus_valid) {
        s_pending_focus_valid = false;
        if (s_alert_overlay == NULL) {
            (void)show_focus_alert(&s_pending_focus);
        } else {
            ui_toast("专注完成提醒：%s",
                     s_pending_focus.was_work ? "该休息一下了" : "可以继续专注了");
        }
    }
}

esp_err_t ui_pages_init(void)
{
    static ui_page_t table[sizeof(s_pages) / sizeof(s_pages[0])];
    const size_t count = sizeof(s_pages) / sizeof(s_pages[0]);

    for (size_t i = 0; i < count; i++) {
        table[i] = *s_pages[i];
    }

    esp_err_t err = ui_page_register(table, count);
    if (err == ESP_OK) {
        (void)ui_core_set_page_change_hook(page_change_hook);
        (void)ui_event_subscribe(TODO_EVENT, TODO_EVENT_DUE_REMINDER,
                                 sizeof(todo_reminder_t), on_todo_due_reminder);
        (void)ui_event_subscribe(FOCUS_EVENT, FOCUS_EVENT_COMPLETED,
                                 sizeof(focus_completed_t), on_focus_completed);
        (void)ui_event_subscribe(WORD_EVENT, WORD_EVENT_CARD_PUSHED,
                                 sizeof(bool), on_word_card_pushed);
    }
    return err;
}
