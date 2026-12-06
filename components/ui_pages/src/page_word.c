/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file page_word.c
 * @brief FR5: Self-maintained flashcard study page with flip, 3-way SSP-MMC
 *        grading, same-session re-queue badge, quick SD book switcher,
 *        personal notebook star toggle, TTS pronunciation, and push-to-desktop.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pages_internal.h"

#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "voice_service.h"
#include "word_service.h"

static const char *TAG = "page_word";

static lv_obj_t *s_parent;
static lv_obj_t *s_book_btn;
static lv_obj_t *s_book_btn_label;
static lv_obj_t *s_progress_label;
static lv_obj_t *s_card;
static lv_obj_t *s_card_label;
static lv_obj_t *s_hint_label;
static lv_obj_t *s_grade_bar;
static lv_obj_t *s_star_btn_label;
static lv_obj_t *s_stats_label;
static int32_t s_content_index;

static EXT_RAM_BSS_ATTR word_item_t s_word;
static bool s_have_word;
static bool s_revealed;
static bool s_is_pushed;

static void render_card(void);

/*
 * Card fetching moved off the LVGL task (R04).
 *
 * word_next() may take the slow path of word_service (fopen/fseek/fread/cJSON
 * in hydrate_index()), which used to run inside button callbacks - i.e. with
 * the LVGL lock held, freezing rendering for the whole SD read.
 *
 * A single resident worker owns the cursor: the UI only raises a request,
 * the worker calls word_next() into s_pending_card, and the result is handed
 * back to the LVGL task through ui_run_async(). s_next_busy coalesces repeated
 * clicks so the cursor advances exactly once per visible card.
 */
static EXT_RAM_BSS_ATTR word_item_t s_pending_card;
static volatile bool s_next_busy;
static TaskHandle_t s_next_task;
static StaticSemaphore_t s_next_lock_buf;
static SemaphoreHandle_t s_next_lock;

static void apply_pending_card(void *arg);
static void show_load_error(void *arg);

/** On-demand worker: no LVGL call, SD I/O stays here; exits after 15 s idle. */
static void word_next_worker(void *arg)
{
    (void)arg;
    for (;;) {
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(15000)) == 0) {
            xSemaphoreTake(s_next_lock, portMAX_DELAY);
            if (!s_next_busy && ulTaskNotifyTake(pdTRUE, 0) == 0) {
                s_next_task = NULL;
                xSemaphoreGive(s_next_lock);
                vTaskDelete(NULL);
            }
            xSemaphoreGive(s_next_lock);
            continue;
        }
        const bool ok = (word_next(&s_pending_card) == ESP_OK);
        (void)ui_run_async(ok ? apply_pending_card : show_load_error, NULL);
    }
}

/** Runs in the LVGL task (button callback / event handler): only a notify. */
static void request_next_card(void)
{
    if (s_next_busy) {
        return;
    }
    if (s_next_lock == NULL) {
        s_next_lock = xSemaphoreCreateMutexStatic(&s_next_lock_buf);
    }
    xSemaphoreTake(s_next_lock, portMAX_DELAY);
    if (s_next_task == NULL) {
        if (xTaskCreate(word_next_worker, "th_word_next", 4096, NULL, 3, &s_next_task) != pdPASS) {
            s_next_task = NULL;
            xSemaphoreGive(s_next_lock);
            SYS_LOGE(TAG, "word_next worker create failed");
            ui_toast("读取词卡失败，请检查存储");
            return;
        }
    }
    s_next_busy = true;
    TaskHandle_t task = s_next_task;
    xSemaphoreGive(s_next_lock);
    (void)xTaskNotifyGive(task);
}

/** Runs in the LVGL task: adopt the card the worker fetched. */
static void apply_pending_card(void *arg)
{
    (void)arg;

    s_word = s_pending_card;
    s_have_word = true;
    s_revealed = false;
    s_is_pushed = false;

    /* Hidden page: keep the state, render when on_show() runs. */
    if (ui_page_current() == UI_PAGE_WORD) {
        render_card();
    }
    s_next_busy = false;
}

/** Runs in the LVGL task: keep the current card, tell the user. */
static void show_load_error(void *arg)
{
    (void)arg;
    s_next_busy = false;
    if (ui_page_current() != UI_PAGE_WORD) {
        return;
    }
    ui_toast("读取词卡失败，请检查存储");
}

/* ------------------------------------------------------------------------ */
/* Rendering                                                                 */
/* ------------------------------------------------------------------------ */

static void render_stats_bar(void)
{
    if (s_stats_label == NULL) {
        return;
    }
    word_stats_t st;
    if (word_stats(&st) == ESP_OK) {
        char buf[128];
        snprintf(buf, sizeof(buf),
                 "今日已学 %u · 连续 %u 天 · 待复习 %u · 掌握 %u/%u · 生词本 %u",
                 (unsigned)st.today_reviewed, (unsigned)st.streak_days,
                 (unsigned)st.due, (unsigned)st.learned, (unsigned)st.total,
                 (unsigned)st.notebook_count);
        lv_label_set_text(s_stats_label, buf);
    } else if (word_book_state() == WORD_BOOK_LOADING) {
        lv_label_set_text(s_stats_label, "词库索引加载中…");
    } else {
        lv_label_set_text(s_stats_label, "词库暂不可用");
    }
}

static void render_book_badge(void)
{
    if (s_book_btn_label != NULL) {
        char buf[128];
        snprintf(buf, sizeof(buf), "词书: %s", word_get_book_title());
        lv_label_set_text(s_book_btn_label, buf);
    }
}

static void render_star_button(void)
{
    if (s_star_btn_label == NULL) {
        return;
    }
    const bool starred = s_have_word && s_word.in_notebook;
    lv_label_set_text(s_star_btn_label, starred ? "★ 已收藏" : "☆ 生词本");
}

static void render_card(void)
{
    render_book_badge();
    render_stats_bar();
    render_star_button();

    if (s_card_label == NULL || s_hint_label == NULL) {
        return;
    }

    const word_book_state_t bst = word_book_state();
    if (!s_have_word) {
        if (bst == WORD_BOOK_LOADING) {
            lv_label_set_text(s_card_label, "词库加载中…");
            lv_label_set_text(s_hint_label, "正在后台建立 SD 卡词书索引");
        } else if (bst == WORD_BOOK_FAILED) {
            lv_label_set_text(s_card_label, "词库加载失败");
            lv_label_set_text(s_hint_label, "请在手机 App 或网页端检查/上传词书");
        } else {
            lv_label_set_text(s_card_label, "当前词书为空");
            lv_label_set_text(s_hint_label, "点击左上角切换词书，或在手机 App 添加生词");
        }
        lv_label_set_text(s_progress_label, "");
        if (s_grade_bar != NULL) {
            lv_obj_add_flag(s_grade_bar, LV_OBJ_FLAG_HIDDEN);
        }
        return;
    }

    if (s_progress_label != NULL) {
        size_t pos = 0, total = 0;
        (void)word_queue_position(&pos, &total);
        char pbuf[96];
        if (s_is_pushed) {
            snprintf(pbuf, sizeof(pbuf), "手机推送词卡 · Lv.%u", (unsigned)s_word.level);
        } else if (s_word.is_requeue) {
            snprintf(pbuf, sizeof(pbuf), "今日 %u / %u · [错词回炉 #%u]",
                     (unsigned)pos, (unsigned)total, (unsigned)s_word.requeue_count);
        } else {
            snprintf(pbuf, sizeof(pbuf), "今日 %u / %u · Lv.%u · 半衰期 %.1f天",
                     (unsigned)pos, (unsigned)total, (unsigned)s_word.level,
                     (double)s_word.halflife);
        }
        lv_label_set_text(s_progress_label, pbuf);
    }

    static EXT_RAM_BSS_ATTR char s_text_buf[1024];
    if (!s_revealed) {
        if (s_word.phonetic[0] != '\0') {
            snprintf(s_text_buf, sizeof(s_text_buf), "%s\n\n%s",
                     s_word.spelling, s_word.phonetic);
        } else {
            snprintf(s_text_buf, sizeof(s_text_buf), "%s", s_word.spelling);
        }
        lv_obj_set_style_text_font(s_card_label, ui_font(UI_FONT_TITLE), 0);
        lv_label_set_text(s_card_label, s_text_buf);
        lv_label_set_text(s_hint_label, "轻触卡片查看释义与双语例句");
        if (s_grade_bar != NULL) {
            lv_obj_add_flag(s_grade_bar, LV_OBJ_FLAG_HIDDEN);
        }
    } else {
        size_t used = 0;
        used += (size_t)snprintf(s_text_buf + used, sizeof(s_text_buf) - used,
                                 "%s  %s\n\n%s",
                                 s_word.spelling, s_word.phonetic,
                                 s_word.meaning[0] ? s_word.meaning : "（暂无释义）");
        if (s_word.example[0] != '\0' && used + 16 < sizeof(s_text_buf)) {
            used += (size_t)snprintf(s_text_buf + used, sizeof(s_text_buf) - used,
                                     "\n\n%s", s_word.example);
        }
        if (s_word.example_cn[0] != '\0' && used + 16 < sizeof(s_text_buf)) {
            used += (size_t)snprintf(s_text_buf + used, sizeof(s_text_buf) - used,
                                     "\n%s", s_word.example_cn);
        }
        if (s_word.note[0] != '\0' && used + 16 < sizeof(s_text_buf)) {
            (void)snprintf(s_text_buf + used, sizeof(s_text_buf) - used,
                           "\n\n笔记：%s", s_word.note);
        }
        lv_obj_set_style_text_font(s_card_label, ui_font(UI_FONT_BODY), 0);
        lv_label_set_text(s_card_label, s_text_buf);
        lv_label_set_text(s_hint_label, "请按记忆程度评分（不认识/模糊将在本次回炉重测）");
        if (s_grade_bar != NULL) {
            lv_obj_remove_flag(s_grade_bar, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static bool apply_pushed_card_if_any(void)
{
    bool speak = false;
    if (!word_take_pushed_card(&s_word, &speak)) {
        return false;
    }
    s_have_word = true;
    s_revealed = true;
    s_is_pushed = true;
    render_card();
    ui_toast("手机推送：%s", s_word.spelling);
    if (speak && voice_service_tts_configured()) {
        (void)voice_service_speak_async_ex(
            s_word.spelling, "{\"tone\":\"calm\",\"text_lang\":\"en\",\"split_method\":\"cut0\"}");
    }
    return true;
}

/* ------------------------------------------------------------------------ */
/* Background workers (SD I/O never runs inside LVGL callbacks)              */
/* ------------------------------------------------------------------------ */

static void star_done_async(void *arg)
{
    const bool added = (arg != NULL);
    s_word.in_notebook = added;
    render_star_button();
    render_stats_bar();
    ui_toast(added ? "已加入生词本" : "已移出生词本");
}

static void star_toggle_worker(void *arg)
{
    word_item_t *copy = (word_item_t *)arg;
    bool now_in = false;
    if (copy != NULL) {
        if (copy->in_notebook) {
            (void)word_notebook_remove(copy->spelling);
            now_in = false;
        } else {
            (void)word_notebook_upsert(copy);
            now_in = true;
        }
        free(copy);
    }
    (void)ui_run_async(star_done_async, (void *)(uintptr_t)(now_in ? 1 : 0));
    vTaskDelete(NULL);
}

static void cycle_book_done_async(void *arg)
{
    char *msg = (char *)arg;
    render_book_badge();
    if (msg != NULL) {
        ui_toast("%s", msg);
        free(msg);
    }
}

static void cycle_book_worker(void *arg)
{
    (void)arg;
    word_book_info_t *books = calloc(16, sizeof(word_book_info_t));
    size_t count = 0;
    char *msg = malloc(128);
    if (books != NULL && word_list_books(books, 16, &count) == ESP_OK && count > 1) {
        const char *cur = word_get_book();
        size_t idx = 0;
        for (size_t i = 0; i < count; i++) {
            if (strcmp(books[i].name, cur) == 0) {
                idx = i;
                break;
            }
        }
        const size_t next = (idx + 1) % count;
        (void)word_set_book(books[next].name);
        if (msg != NULL) {
            snprintf(msg, 128, "切换词书：%s", books[next].title);
        }
    } else if (msg != NULL) {
        snprintf(msg, 128, "当前仅有 1 本词书，可在手机 App 上传更多");
    }
    free(books);
    (void)ui_run_async(cycle_book_done_async, msg);
    vTaskDelete(NULL);
}

/* ------------------------------------------------------------------------ */
/* Button callbacks                                                          */
/* ------------------------------------------------------------------------ */

static void card_clicked_cb(lv_event_t *e)
{
    (void)e;
    if (!s_have_word) {
        request_next_card();
        return;
    }
    if (!s_revealed) {
        s_revealed = true;
        render_card();
    }
}

static void grade_clicked_cb(lv_event_t *e)
{
    /* Ignore a second tap while the next card is being fetched: the current
     * card is still on screen, so an unguarded tap would grade it twice. */
    if (!s_have_word || s_next_busy) {
        return;
    }
    const word_review_result_t grade =
        (word_review_result_t)(uintptr_t)lv_event_get_user_data(e);

    if (s_is_pushed || s_word.id == 0) {
        (void)word_review_by_spelling(s_word.spelling, grade, 0);
    } else {
        (void)word_review(s_word.id, grade);
    }
    request_next_card();
}

static void speak_clicked_cb(lv_event_t *e)
{
    (void)e;
    if (!s_have_word || s_word.spelling[0] == '\0') {
        return;
    }
    if (!voice_service_tts_configured()) {
        ui_toast("请先配置语音合成端点");
        return;
    }
    if (voice_service_speak_async_ex(
            s_word.spelling, "{\"tone\":\"calm\",\"text_lang\":\"en\",\"split_method\":\"cut0\"}") == ESP_OK) {
        ui_toast("朗读：%s", s_word.spelling);
    } else {
        ui_toast("朗读暂不可用");
    }
}

static void star_clicked_cb(lv_event_t *e)
{
    (void)e;
    if (!s_have_word || s_word.spelling[0] == '\0') {
        return;
    }
    word_item_t *copy = malloc(sizeof(word_item_t));
    if (copy == NULL) {
        return;
    }
    *copy = s_word;
    if (xTaskCreate(star_toggle_worker, "th_nb_star", 4096, copy, 3, NULL) != pdPASS) {
        free(copy);
        ui_toast("操作失败");
    }
}

static void book_switch_cb(lv_event_t *e)
{
    (void)e;
    if (xTaskCreate(cycle_book_worker, "th_book_cy", 4096, NULL, 3, NULL) != pdPASS) {
        ui_toast("切换失败");
    }
}

static void restart_clicked_cb(lv_event_t *e)
{
    (void)e;
    (void)word_restart_queue();
    request_next_card();
    ui_toast("已重新开始今日队列");
}

/* ------------------------------------------------------------------------ */
/* Events                                                                    */
/* ------------------------------------------------------------------------ */

static esp_err_t on_word_event(int32_t event_id, void *data)
{
    (void)data;
    const bool visible = (ui_page_current() == UI_PAGE_WORD);

    if (event_id == WORD_EVENT_CARD_PUSHED) {
        (void)apply_pushed_card_if_any();
    } else if (event_id == WORD_EVENT_LOADED) {
        /* 页面绑定的 LOADED：隐藏时由 ui_core 延迟重放（show 之后才会走到
         * 这里），因此这里只在可见时推进游标——取卡本身交给 worker。 */
        if (visible && !apply_pushed_card_if_any()) {
            request_next_card();
        }
    } else if (event_id == WORD_EVENT_BOOK_LOADING || event_id == WORD_EVENT_LOAD_FAILED) {
        s_have_word = false;
        s_revealed = false;
        if (visible) {
            render_card();
        }
    } else if (event_id == WORD_EVENT_BOOKS_CHANGED) {
        if (s_have_word) {
            s_word.in_notebook = word_notebook_contains(s_word.spelling);
        }
        if (visible) {
            render_card();
        }
    }
    return ESP_OK;
}

/* ------------------------------------------------------------------------ */
/* Content block (destroy on hide, rebuild on show to save internal RAM)     */
/* ------------------------------------------------------------------------ */

static void content_destroy(void)
{
    if (s_card != NULL) {
        lv_obj_delete(s_card);
        s_card = NULL;
        s_card_label = NULL;
    }
    if (s_hint_label != NULL) {
        lv_obj_delete(s_hint_label);
        s_hint_label = NULL;
    }
}

static bool content_create(lv_obj_t *parent)
{
    if (parent == NULL || s_card != NULL) {
        return s_card != NULL;
    }

    s_card = lv_button_create(parent);
    if (s_card == NULL) {
        return false;
    }
    lv_obj_set_width(s_card, LV_PCT(100));
    lv_obj_set_flex_grow(s_card, 1);
    page_style_surface(s_card, UI_CARD_RADIUS + 2);
    lv_obj_set_style_bg_color(s_card, UI_COLOR_SURFACE_ALT, LV_STATE_PRESSED);
    lv_obj_set_style_border_color(s_card, UI_COLOR_BORDER_STRONG, LV_STATE_PRESSED);
    lv_obj_set_style_pad_all(s_card, 20, 0);
    lv_obj_set_flex_flow(s_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_card, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_add_event_cb(s_card, card_clicked_cb, LV_EVENT_CLICKED, NULL);

    s_card_label = lv_label_create(s_card);
    lv_obj_set_width(s_card_label, LV_PCT(100));
    lv_label_set_long_mode(s_card_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(s_card_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_card_label, ui_font(UI_FONT_TITLE), 0);
    lv_obj_set_style_text_color(s_card_label, UI_COLOR_TEXT, 0);

    s_hint_label = lv_label_create(parent);
    lv_obj_set_width(s_hint_label, LV_PCT(100));
    lv_obj_set_style_text_align(s_hint_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_hint_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_hint_label, UI_COLOR_TEXT_MUTED, 0);

    lv_obj_move_to_index(s_card, s_content_index);
    lv_obj_move_to_index(s_hint_label, s_content_index + 1);
    return true;
}

/* ------------------------------------------------------------------------ */
/* Page lifecycle                                                            */
/* ------------------------------------------------------------------------ */

static lv_obj_t *make_pill_btn(lv_obj_t *parent, const char *text, lv_color_t bg,
                               lv_color_t fg, lv_event_cb_t cb, void *ud,
                               lv_obj_t **out_label)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_height(btn, 42);
    lv_obj_set_style_bg_color(btn, bg, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(btn, UI_CARD_RADIUS, 0);
    lv_obj_set_style_border_width(btn, 1, 0);
    lv_obj_set_style_border_color(btn, UI_COLOR_BORDER, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_set_style_pad_hor(btn, 14, 0);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, ud);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_font(lbl, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(lbl, fg, 0);
    lv_obj_center(lbl);
    if (out_label != NULL) {
        *out_label = lbl;
    }
    return btn;
}

static esp_err_t word_create(lv_obj_t *parent)
{
    (void)page_header_create(parent, "单词背诵");
    s_parent = parent;

    /* Top meta bar: quick book switcher + queue progress */
    lv_obj_t *meta = lv_obj_create(parent);
    lv_obj_remove_style_all(meta);
    lv_obj_set_size(meta, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(meta, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(meta, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(meta, LV_OBJ_FLAG_SCROLLABLE);

    s_book_btn = make_pill_btn(meta, "词书: 加载中", UI_COLOR_SURFACE_ALT, UI_COLOR_PRIMARY,
                               book_switch_cb, NULL, &s_book_btn_label);
    lv_obj_set_height(s_book_btn, 32);

    s_progress_label = lv_label_create(meta);
    lv_obj_set_style_text_font(s_progress_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_progress_label, UI_COLOR_TEXT_SUB, 0);

    s_content_index = (int32_t)lv_obj_get_child_count(parent);
    if (!content_create(parent)) {
        return ESP_ERR_NO_MEM;
    }

    /* 3-way grading bar */
    s_grade_bar = lv_obj_create(parent);
    lv_obj_remove_style_all(s_grade_bar);
    lv_obj_set_size(s_grade_bar, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_grade_bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(s_grade_bar, 10, 0);
    lv_obj_remove_flag(s_grade_bar, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *b1 = make_pill_btn(s_grade_bar, "不认识", UI_COLOR_DANGER, UI_COLOR_TEXT,
                                 grade_clicked_cb, (void *)(uintptr_t)WORD_REVIEW_UNKNOWN, NULL);
    lv_obj_t *b2 = make_pill_btn(s_grade_bar, "模糊", UI_COLOR_WARNING, lv_color_hex(0x09090B),
                                 grade_clicked_cb, (void *)(uintptr_t)WORD_REVIEW_FUZZY, NULL);
    lv_obj_t *b3 = make_pill_btn(s_grade_bar, "认识", UI_COLOR_SUCCESS, lv_color_hex(0x09090B),
                                 grade_clicked_cb, (void *)(uintptr_t)WORD_REVIEW_KNOWN, NULL);
    lv_obj_set_flex_grow(b1, 1);
    lv_obj_set_flex_grow(b2, 1);
    lv_obj_set_flex_grow(b3, 1);

    /* Utility bar + stats */
    lv_obj_t *util = lv_obj_create(parent);
    lv_obj_remove_style_all(util);
    lv_obj_set_size(util, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(util, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(util, 8, 0);
    lv_obj_set_flex_align(util, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(util, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *u_speak = make_pill_btn(util, "朗读", UI_COLOR_SURFACE_ALT, UI_COLOR_TEXT,
                                      speak_clicked_cb, NULL, NULL);
    lv_obj_t *u_star = make_pill_btn(util, "☆ 生词本", UI_COLOR_SURFACE_ALT, UI_COLOR_WARNING,
                                     star_clicked_cb, NULL, &s_star_btn_label);
    lv_obj_t *u_rst = make_pill_btn(util, "重头开始", UI_COLOR_SURFACE_ALT, UI_COLOR_TEXT_SUB,
                                    restart_clicked_cb, NULL, NULL);
    lv_obj_set_height(u_speak, 34);
    lv_obj_set_height(u_star, 34);
    lv_obj_set_height(u_rst, 34);

    s_stats_label = lv_label_create(parent);
    lv_obj_set_width(s_stats_label, LV_PCT(100));
    lv_obj_set_style_text_align(s_stats_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_stats_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_stats_label, UI_COLOR_TEXT_MUTED, 0);

    /*
     * LOADED is a pure "the queue is ready, fetch the next card" repaint
     * trigger: bind it to the page so a hidden page only gets it replayed on
     * show (page_defer_repaint / page_replay_deferred) instead of advancing the
     * cursor behind the user's back. The other ids keep the plain subscription
     * they had through the old ANY_ID binding.
     */
    (void)ui_event_bind(WORD_EVENT, WORD_EVENT_LOADED, UI_PAGE_WORD, 0);
    (void)ui_event_subscribe(WORD_EVENT, WORD_EVENT_CARD_PUSHED, 0, on_word_event);
    (void)ui_event_subscribe(WORD_EVENT, WORD_EVENT_BOOK_LOADING, 0, on_word_event);
    (void)ui_event_subscribe(WORD_EVENT, WORD_EVENT_LOAD_FAILED, 0, on_word_event);
    (void)ui_event_subscribe(WORD_EVENT, WORD_EVENT_BOOKS_CHANGED, 0, on_word_event);
    return ESP_OK;
}

static esp_err_t word_on_show(void)
{
    if (!content_create(s_parent)) {
        return ESP_ERR_NO_MEM;
    }
    if (apply_pushed_card_if_any()) {
        return ESP_OK;
    }
    if (!s_have_word && word_book_state() == WORD_BOOK_READY) {
        request_next_card();
    } else {
        if (s_have_word) {
            s_word.in_notebook = word_notebook_contains(s_word.spelling);
        }
        render_card();
    }
    return ESP_OK;
}

static esp_err_t word_on_hide(void)
{
    content_destroy();
    return ESP_OK;
}

static esp_err_t word_destroy(void)
{
    s_parent = NULL;
    s_book_btn = NULL;
    s_book_btn_label = NULL;
    s_progress_label = NULL;
    s_card = NULL;
    s_card_label = NULL;
    s_hint_label = NULL;
    s_grade_bar = NULL;
    s_star_btn_label = NULL;
    s_stats_label = NULL;
    return ESP_OK;
}

const ui_page_t page_word = {
    .id = UI_PAGE_WORD,
    .name = "word",
    .create = word_create,
    .on_show = word_on_show,
    .on_hide = word_on_hide,
    .destroy = word_destroy,
};
