/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file page_word.c
 * @brief Editorial 2-column Bento flashcard study page for 800x480 screen.
 *
 * Layout (zero-scroll 772x408 usable canvas, dark-gallery aesthetic matching
 * page_weather.c, page_calendar.c, and page_todo.c):
 *   - Header (44 px):
 *       [Back] "单词背诵"        [词书: ...] [朗读] [☆ 生词本]
 *   - Main Bento Split (flex_grow=1, ~352 px tall):
 *       Left Column (flex_grow=1, ~520 px):
 *         1. Hero Flashcard (flex_grow=1):
 *            - Top meta row: queue/requeue/push pill + Lv./halflife caption
 *            - Giant spelling (UI_FONT_HUGE) + accent phonetic
 *            - Reveal area (divider + meaning + scrollable bilingual example/note)
 *            - Unrevealed prompt: "轻触卡片查看释义与双语例句"
 *         2. Bottom Action Bar (46 px):
 *            - Unrevealed: full-width [查看释义] white CTA
 *            - Revealed  : 3-way SSP-MMC grading [不认识] [模糊] [认识]
 *       Right Column (240 px):
 *         1. Today Progress Card: streak badge, today_reviewed / daily_target,
 *            hairline progress bar.
 *         2. Book Stats Card: 待复习 / 已掌握 / 生词本 KV rows + [重头开始队列].
 *
 * Performance & memory invariants preserved:
 *   - On-demand word_next_worker (15 s idle auto-delete) keeps SD I/O off LVGL
 *   - Flashcard inner content destroyed on_hide() and rebuilt on_show()
 *   - Dirty-checked label updates, zero blocking disk/NVS calls in callbacks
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

/* Shell containers (built once) */
static lv_obj_t *s_book_btn_label;
static lv_obj_t *s_star_btn;
static lv_obj_t *s_star_btn_label;
static lv_obj_t *s_card_slot;
static lv_obj_t *s_reveal_btn;
static lv_obj_t *s_grade_bar;

/* Right Bento dashboard widgets (lightweight shell) */
static lv_obj_t *s_streak_pill;
static lv_obj_t *s_streak_label;
static lv_obj_t *s_today_big;
static lv_obj_t *s_today_bar;
static lv_obj_t *s_stat_due;
static lv_obj_t *s_stat_learned;
static lv_obj_t *s_stat_nb;

/* Dynamic flashcard content (destroyed on_hide, rebuilt on_show) */
static lv_obj_t *s_card;
static lv_obj_t *s_queue_pill;
static lv_obj_t *s_queue_label;
static lv_obj_t *s_meta_label;
static lv_obj_t *s_spelling_label;
static lv_obj_t *s_phonetic_label;
static lv_obj_t *s_prompt_label;
static lv_obj_t *s_reveal_wrap;
static lv_obj_t *s_meaning_label;
static lv_obj_t *s_example_label;
static lv_obj_t *s_example_cn_label;
static lv_obj_t *s_note_label;

static EXT_RAM_BSS_ATTR word_item_t s_word;
static EXT_RAM_BSS_ATTR word_item_t s_prev_word;
static bool s_have_word;
static bool s_have_prev;
static bool s_revealed;
static bool s_is_pushed;
static lv_obj_t *s_book_picker_overlay;
static lv_obj_t *s_prev_btn;

static void render_card(void);

/* ------------------------------------------------------------------------ */
/* On-demand card fetcher (SD I/O off LVGL task, exits after 15 s idle)      */
/* ------------------------------------------------------------------------ */

static EXT_RAM_BSS_ATTR word_item_t s_pending_card;
static volatile bool s_next_busy;
static TaskHandle_t s_next_task;
static StaticSemaphore_t s_next_lock_buf;
static SemaphoreHandle_t s_next_lock;

static void apply_pending_card(void *arg);
static void show_load_error(void *arg);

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

static void apply_pending_card(void *arg)
{
    (void)arg;
    s_word = s_pending_card;
    s_have_word = true;
    s_revealed = false;
    s_is_pushed = false;

    if (ui_page_current() == UI_PAGE_WORD) {
        render_card();
    }
    s_next_busy = false;
}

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
/* Helpers                                                                   */
/* ------------------------------------------------------------------------ */

static void label_set_if_diff(lv_obj_t *label, const char *text)
{
    if (label == NULL || text == NULL) {
        return;
    }
    if (strcmp(lv_label_get_text(label), text) != 0) {
        lv_label_set_text(label, text);
    }
}

static void set_visible(lv_obj_t *obj, bool visible)
{
    if (obj == NULL) {
        return;
    }
    const bool hidden = lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN);
    if (visible && hidden) {
        lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
    } else if (!visible && !hidden) {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

/* ------------------------------------------------------------------------ */
/* Rendering                                                                 */
/* ------------------------------------------------------------------------ */

static void render_dashboard(void)
{
    word_stats_t st;
    if (word_stats(&st) == ESP_OK) {
        const uint32_t daily = word_get_daily_count();
        const uint32_t target = (daily > 0) ? daily : WORD_DEFAULT_DAILY_COUNT;
        const bool goal_met = (st.today_reviewed >= target);

        char buf[32];
        snprintf(buf, sizeof(buf), "%u / %u", (unsigned)st.today_reviewed, (unsigned)target);
        label_set_if_diff(s_today_big, buf);
        if (s_today_big != NULL) {
            lv_obj_set_style_text_color(s_today_big,
                                        goal_met ? UI_COLOR_SUCCESS : UI_COLOR_TEXT, 0);
        }

        if (s_today_bar != NULL) {
            int32_t pct = (int32_t)((st.today_reviewed * 100u) / target);
            if (pct > 100) pct = 100;
            if (lv_bar_get_value(s_today_bar) != pct) {
                lv_bar_set_value(s_today_bar, pct, LV_ANIM_OFF);
            }
            lv_obj_set_style_bg_color(s_today_bar,
                                      goal_met ? UI_COLOR_SUCCESS : UI_COLOR_PRIMARY,
                                      LV_PART_INDICATOR);
        }

        snprintf(buf, sizeof(buf), "连续 %u 天", (unsigned)st.streak_days);
        label_set_if_diff(s_streak_label, buf);
        if (s_streak_label != NULL && s_streak_pill != NULL) {
            const lv_color_t sc = (st.streak_days > 0) ? UI_COLOR_WARNING : UI_COLOR_TEXT_MUTED;
            lv_obj_set_style_text_color(s_streak_label, sc, 0);
            lv_obj_set_style_border_color(s_streak_pill,
                                          (st.streak_days > 0) ? UI_COLOR_WARNING : UI_COLOR_BORDER,
                                          0);
        }

        snprintf(buf, sizeof(buf), "%u", (unsigned)st.due);
        label_set_if_diff(s_stat_due, buf);
        if (s_stat_due != NULL) {
            lv_obj_set_style_text_color(s_stat_due,
                                        st.due > 0 ? UI_COLOR_WARNING : UI_COLOR_SUCCESS, 0);
        }

        snprintf(buf, sizeof(buf), "%u / %u", (unsigned)st.learned, (unsigned)st.total);
        label_set_if_diff(s_stat_learned, buf);

        snprintf(buf, sizeof(buf), "%u", (unsigned)st.notebook_count);
        label_set_if_diff(s_stat_nb, buf);
    } else if (word_book_state() == WORD_BOOK_LOADING) {
        label_set_if_diff(s_today_big, "加载中");
        label_set_if_diff(s_stat_due, "--");
        label_set_if_diff(s_stat_learned, "--");
        label_set_if_diff(s_stat_nb, "--");
    } else {
        label_set_if_diff(s_today_big, "--");
        label_set_if_diff(s_stat_due, "--");
        label_set_if_diff(s_stat_learned, "--");
        label_set_if_diff(s_stat_nb, "--");
    }
}

static void render_book_badge(void)
{
    if (s_book_btn_label != NULL) {
        char buf[96];
        snprintf(buf, sizeof(buf), "词书: %s", word_get_book_title());
        label_set_if_diff(s_book_btn_label, buf);
    }
}

static void render_star_button(void)
{
    if (s_star_btn_label == NULL || s_star_btn == NULL) {
        return;
    }
    const bool starred = s_have_word && s_word.in_notebook;
    label_set_if_diff(s_star_btn_label, starred ? "★ 已收藏" : "☆ 生词本");
    lv_obj_set_style_text_color(s_star_btn_label,
                                starred ? UI_COLOR_WARNING : UI_COLOR_TEXT_SUB, 0);
    lv_obj_set_style_border_color(s_star_btn,
                                  starred ? UI_COLOR_WARNING : UI_COLOR_BORDER, 0);
}

static void render_card(void)
{
    render_book_badge();
    render_dashboard();
    render_star_button();

    if (s_card == NULL || s_spelling_label == NULL) {
        return;
    }

    const word_book_state_t bst = word_book_state();
    if (!s_have_word) {
        set_visible(s_queue_pill, false);
        label_set_if_diff(s_meta_label, "");
        set_visible(s_phonetic_label, false);
        set_visible(s_reveal_wrap, false);
        set_visible(s_prompt_label, true);
        set_visible(s_reveal_btn, false);
        set_visible(s_grade_bar, false);

        lv_obj_set_style_text_font(s_spelling_label, ui_font(UI_FONT_TITLE), 0);
        if (bst == WORD_BOOK_LOADING) {
            label_set_if_diff(s_spelling_label, "词库加载中…");
            label_set_if_diff(s_prompt_label, "正在后台建立 SD 卡词书索引");
        } else if (bst == WORD_BOOK_FAILED) {
            label_set_if_diff(s_spelling_label, "词库加载失败");
            label_set_if_diff(s_prompt_label, "请在手机 App 或网页端检查/上传词书");
        } else {
            label_set_if_diff(s_spelling_label, "当前词书为空");
            label_set_if_diff(s_prompt_label, "点击顶部切换词书，或在手机 App 添加生词");
        }
        return;
    }

    /* Top queue badge & SSP-MMC metadata */
    size_t pos = 0, total = 0;
    (void)word_queue_position(&pos, &total);
    char qbuf[48];
    lv_color_t qcolor = UI_COLOR_TEXT_SUB;
    if (s_is_pushed) {
        strlcpy(qbuf, "手机推送", sizeof(qbuf));
        qcolor = UI_COLOR_ACCENT;
    } else if (s_word.is_requeue) {
        snprintf(qbuf, sizeof(qbuf), "错词回炉 #%u", (unsigned)s_word.requeue_count);
        qcolor = UI_COLOR_WARNING;
    } else {
        snprintf(qbuf, sizeof(qbuf), "今日 %u / %u", (unsigned)pos, (unsigned)total);
        qcolor = UI_COLOR_TEXT_SUB;
    }
    set_visible(s_queue_pill, true);
    label_set_if_diff(s_queue_label, qbuf);
    lv_obj_set_style_text_color(s_queue_label, qcolor, 0);
    lv_obj_set_style_border_color(s_queue_pill,
                                  (s_is_pushed || s_word.is_requeue) ? qcolor : UI_COLOR_BORDER, 0);

    char mbuf[48];
    snprintf(mbuf, sizeof(mbuf), "Lv.%u · 半衰期 %.1f天",
             (unsigned)s_word.level, (double)s_word.halflife);
    label_set_if_diff(s_meta_label, mbuf);

    /* Spelling + Phonetic */
    const bool long_word = (strlen(s_word.spelling) > 15);
    lv_obj_set_style_text_font(s_spelling_label,
                               ui_font(long_word ? UI_FONT_TITLE : UI_FONT_HUGE), 0);
    label_set_if_diff(s_spelling_label, s_word.spelling);

    const bool has_phon = (s_word.phonetic[0] != '\0');
    set_visible(s_phonetic_label, has_phon);
    if (has_phon) {
        label_set_if_diff(s_phonetic_label, s_word.phonetic);
    }

    if (!s_revealed) {
        set_visible(s_reveal_wrap, false);
        set_visible(s_prompt_label, true);
        label_set_if_diff(s_prompt_label, "轻触卡片或下方按钮查看释义与例句");
        set_visible(s_reveal_btn, true);
        set_visible(s_grade_bar, false);
    } else {
        set_visible(s_prompt_label, false);
        set_visible(s_reveal_wrap, true);
        if (s_reveal_wrap != NULL) {
            lv_obj_scroll_to_y(s_reveal_wrap, 0, LV_ANIM_OFF);
        }

        label_set_if_diff(s_meaning_label,
                          s_word.meaning[0] ? s_word.meaning : "（暂无释义）");

        const bool has_ex = (s_word.example[0] != '\0');
        set_visible(s_example_label, has_ex);
        if (has_ex) {
            label_set_if_diff(s_example_label, s_word.example);
        }

        const bool has_ex_cn = (s_word.example_cn[0] != '\0');
        set_visible(s_example_cn_label, has_ex_cn);
        if (has_ex_cn) {
            label_set_if_diff(s_example_cn_label, s_word.example_cn);
        }

        const bool has_note = (s_word.note[0] != '\0');
        set_visible(s_note_label, has_note);
        if (has_note) {
            char nbuf[WORD_NOTE_MAX + 16];
            snprintf(nbuf, sizeof(nbuf), "笔记：%s", s_word.note);
            label_set_if_diff(s_note_label, nbuf);
        }

        set_visible(s_reveal_btn, false);
        set_visible(s_grade_bar, true);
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
    render_dashboard();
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

static void book_picker_close(void)
{
    if (s_book_picker_overlay != NULL) {
        lv_obj_delete(s_book_picker_overlay);
        s_book_picker_overlay = NULL;
    }
}

typedef struct {
    char name[WORD_BOOK_NAME_MAX];
    char title[WORD_BOOK_TITLE_MAX];
} book_pick_req_t;

static void book_select_done_async(void *arg)
{
    char *msg = (char *)arg;
    render_book_badge();
    if (msg != NULL) {
        ui_toast("%s", msg);
        free(msg);
    }
}

static void book_select_worker(void *arg)
{
    book_pick_req_t *req = (book_pick_req_t *)arg;
    char *msg = malloc(128);
    if (req != NULL) {
        (void)word_set_book(req->name);
        if (msg != NULL) {
            snprintf(msg, 128, "已切换词书：%s", req->title);
        }
        free(req);
    }
    (void)ui_run_async(book_select_done_async, msg);
    vTaskDelete(NULL);
}

static void book_picker_backdrop_cb(lv_event_t *e)
{
    if (lv_event_get_target(e) == s_book_picker_overlay) {
        book_picker_close();
    }
}

static void book_picker_close_cb(lv_event_t *e)
{
    (void)e;
    book_picker_close();
}

static void book_picker_item_cb(lv_event_t *e)
{
    lv_obj_t *btn = lv_event_get_target(e);
    const char *name = (const char *)lv_event_get_user_data(e);
    if (name == NULL || name[0] == '\0') {
        book_picker_close();
        return;
    }
    const char *title = (const char *)lv_obj_get_user_data(btn);
    if (strcmp(name, word_get_book()) == 0) {
        book_picker_close();
        return;
    }
    book_pick_req_t *req = calloc(1, sizeof(*req));
    if (req != NULL) {
        strlcpy(req->name, name, sizeof(req->name));
        strlcpy(req->title, (title != NULL && title[0]) ? title : name, sizeof(req->title));
        if (xTaskCreate(book_select_worker, "th_book_sel", 4096, req, 3, NULL) != pdPASS) {
            free(req);
            ui_toast("切换失败");
        }
    }
    book_picker_close();
}

typedef struct {
    word_book_info_t books[16];
    size_t count;
} book_list_payload_t;

static EXT_RAM_BSS_ATTR book_list_payload_t s_picker_books;

static void book_picker_open_async(void *arg)
{
    (void)arg;
    if (ui_page_current() != UI_PAGE_WORD) {
        return;
    }
    book_picker_close();

    if (s_picker_books.count == 0) {
        ui_toast("暂无可用词书，请在手机 App 或网页端上传");
        return;
    }

    s_book_picker_overlay = lv_obj_create(lv_layer_top());
    if (s_book_picker_overlay == NULL) {
        return;
    }
    lv_obj_remove_style_all(s_book_picker_overlay);
    lv_obj_set_size(s_book_picker_overlay, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_book_picker_overlay, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_book_picker_overlay, LV_OPA_70, 0);
    lv_obj_add_flag(s_book_picker_overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_book_picker_overlay, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_book_picker_overlay, book_picker_backdrop_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *modal = lv_obj_create(s_book_picker_overlay);
    if (modal == NULL) {
        book_picker_close();
        return;
    }
    lv_obj_remove_style_all(modal);
    lv_obj_set_size(modal, 520, 360);
    lv_obj_center(modal);
    page_style_surface(modal, UI_CARD_RADIUS);
    lv_obj_set_style_border_color(modal, UI_COLOR_BORDER_STRONG, 0);
    lv_obj_set_style_pad_all(modal, 16, 0);
    lv_obj_set_style_pad_row(modal, 10, 0);
    lv_obj_set_flex_flow(modal, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(modal, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *hdr = lv_obj_create(modal);
    lv_obj_remove_style_all(hdr);
    lv_obj_set_width(hdr, LV_PCT(100));
    lv_obj_set_height(hdr, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(hdr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(hdr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *ttl = lv_label_create(hdr);
    lv_label_set_text_fmt(ttl, "选择词书 (%u)", (unsigned)s_picker_books.count);
    lv_obj_set_style_text_font(ttl, ui_font(UI_FONT_TITLE), 0);
    lv_obj_set_style_text_color(ttl, UI_COLOR_TEXT, 0);

    lv_obj_t *cls = lv_button_create(hdr);
    lv_obj_set_size(cls, 68, 34);
    page_style_button(cls, UI_COLOR_SURFACE_ALT, UI_COLOR_TEXT_SUB, true);
    lv_obj_t *cl = lv_label_create(cls);
    lv_label_set_text(cl, "关闭");
    lv_obj_set_style_text_font(cl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(cl, UI_COLOR_TEXT_SUB, 0);
    lv_obj_center(cl);
    lv_obj_add_event_cb(cls, book_picker_close_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *list = lv_obj_create(modal);
    lv_obj_remove_style_all(list);
    lv_obj_set_width(list, LV_PCT(100));
    lv_obj_set_flex_grow(list, 1);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list, 8, 0);
    lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);

    const char *cur = word_get_book();
    for (size_t i = 0; i < s_picker_books.count; i++) {
        const word_book_info_t *b = &s_picker_books.books[i];
        const bool active = (strcmp(b->name, cur) == 0);

        lv_obj_t *row = lv_button_create(list);
        lv_obj_set_width(row, LV_PCT(100));
        lv_obj_set_height(row, 48);
        page_style_button(row,
                          active ? UI_COLOR_PRIMARY : UI_COLOR_PILL_BG,
                          active ? UI_COLOR_ON_PRIMARY : UI_COLOR_TEXT,
                          false);
        lv_obj_set_style_radius(row, 10, 0);
        lv_obj_set_style_pad_hor(row, 14, 0);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);

        lv_obj_t *name_lbl = lv_label_create(row);
        lv_label_set_text_fmt(name_lbl, "%s%s", active ? "✓ " : "",
                              b->title[0] ? b->title : b->name);
        lv_obj_set_flex_grow(name_lbl, 1);
        lv_label_set_long_mode(name_lbl, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_style_text_font(name_lbl, ui_font(UI_FONT_BODY), 0);
        lv_obj_set_style_text_color(name_lbl,
                                    active ? UI_COLOR_ON_PRIMARY : UI_COLOR_TEXT, 0);

        lv_obj_t *cnt_lbl = lv_label_create(row);
        lv_label_set_text_fmt(cnt_lbl, "%u 词", (unsigned)b->word_count);
        lv_obj_set_style_text_font(cnt_lbl, ui_font(UI_FONT_SMALL), 0);
        lv_obj_set_style_text_color(cnt_lbl,
                                    active ? UI_COLOR_ON_PRIMARY : UI_COLOR_TEXT_MUTED, 0);

        lv_obj_set_user_data(row, (void *)b->title);
        lv_obj_add_event_cb(row, book_picker_item_cb, LV_EVENT_CLICKED, (void *)b->name);
    }
}

static void list_books_worker(void *arg)
{
    (void)arg;
    size_t count = 0;
    if (word_list_books(s_picker_books.books, 16, &count) != ESP_OK) {
        count = 0;
    }
    s_picker_books.count = count;
    (void)ui_run_async(book_picker_open_async, NULL);
    vTaskDelete(NULL);
}

/* ------------------------------------------------------------------------ */
/* Button callbacks                                                          */
/* ------------------------------------------------------------------------ */

static void card_reveal_cb(lv_event_t *e)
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
    if (!s_have_word || s_next_busy) {
        return;
    }
    const word_review_result_t grade =
        (word_review_result_t)(uintptr_t)lv_event_get_user_data(e);

    s_prev_word = s_word;
    s_have_prev = true;

    if (s_is_pushed || s_word.id == 0) {
        (void)word_review_by_spelling(s_word.spelling, grade, 0);
    } else {
        (void)word_review(s_word.id, grade);
    }
    request_next_card();
}

static void prev_word_clicked_cb(lv_event_t *e)
{
    (void)e;
    if (!s_have_prev) {
        ui_toast("还没有上一词");
        return;
    }
    s_word = s_prev_word;
    s_have_word = true;
    s_revealed = true;
    s_is_pushed = false;
    s_have_prev = false;
    render_card();
    ui_toast("已返回上一词，可重新评分");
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
    if (xTaskCreate(list_books_worker, "th_book_ls", 4096, NULL, 3, NULL) != pdPASS) {
        ui_toast("打开词书列表失败");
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
/* Dynamic flashcard content (destroy on_hide, rebuild on_show)              */
/* ------------------------------------------------------------------------ */

static void content_destroy(void)
{
    if (s_card != NULL) {
        lv_obj_delete(s_card);
        s_card = NULL;
    }
    s_queue_pill = NULL;
    s_queue_label = NULL;
    s_meta_label = NULL;
    s_spelling_label = NULL;
    s_phonetic_label = NULL;
    s_prompt_label = NULL;
    s_reveal_wrap = NULL;
    s_meaning_label = NULL;
    s_example_label = NULL;
    s_example_cn_label = NULL;
    s_note_label = NULL;
}

static bool content_create(void)
{
    if (s_card_slot == NULL || s_card != NULL) {
        return s_card != NULL;
    }

    s_card = lv_obj_create(s_card_slot);
    if (s_card == NULL) {
        return false;
    }
    lv_obj_remove_style_all(s_card);
    lv_obj_set_size(s_card, LV_PCT(100), LV_PCT(100));
    page_style_surface(s_card, UI_CARD_RADIUS);
    lv_obj_set_style_bg_color(s_card, UI_COLOR_SURFACE_ALT, LV_STATE_PRESSED);
    lv_obj_set_style_border_color(s_card, UI_COLOR_BORDER_STRONG, LV_STATE_PRESSED);
    lv_obj_set_style_pad_hor(s_card, 20, 0);
    lv_obj_set_style_pad_ver(s_card, 14, 0);
    lv_obj_set_style_pad_row(s_card, 8, 0);
    lv_obj_set_flex_flow(s_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(s_card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_card, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_card, card_reveal_cb, LV_EVENT_CLICKED, NULL);

    /* Top meta row inside card */
    lv_obj_t *top = lv_obj_create(s_card);
    lv_obj_remove_style_all(top);
    lv_obj_set_width(top, LV_PCT(100));
    lv_obj_set_height(top, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(top, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(top, LV_OBJ_FLAG_CLICKABLE);

    s_queue_pill = lv_obj_create(top);
    lv_obj_remove_style_all(s_queue_pill);
    lv_obj_set_size(s_queue_pill, LV_SIZE_CONTENT, 24);
    lv_obj_set_style_bg_color(s_queue_pill, UI_COLOR_PILL_BG, 0);
    lv_obj_set_style_bg_opa(s_queue_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_queue_pill, 1, 0);
    lv_obj_set_style_border_color(s_queue_pill, UI_COLOR_BORDER, 0);
    lv_obj_set_style_border_opa(s_queue_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_queue_pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(s_queue_pill, 10, 0);
    lv_obj_set_flex_flow(s_queue_pill, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_queue_pill, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(s_queue_pill, LV_OBJ_FLAG_SCROLLABLE);

    s_queue_label = lv_label_create(s_queue_pill);
    lv_label_set_text(s_queue_label, "");
    lv_obj_set_style_text_font(s_queue_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_queue_label, UI_COLOR_TEXT_SUB, 0);

    s_meta_label = lv_label_create(top);
    lv_label_set_text(s_meta_label, "");
    lv_obj_set_style_text_font(s_meta_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_meta_label, UI_COLOR_TEXT_MUTED, 0);

    /* Word spelling + phonetic */
    s_spelling_label = lv_label_create(s_card);
    lv_obj_set_width(s_spelling_label, LV_PCT(100));
    lv_label_set_long_mode(s_spelling_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(s_spelling_label, ui_font(UI_FONT_HUGE), 0);
    lv_obj_set_style_text_color(s_spelling_label, UI_COLOR_TEXT, 0);
    lv_label_set_text(s_spelling_label, "");

    s_phonetic_label = lv_label_create(s_card);
    lv_obj_set_width(s_phonetic_label, LV_PCT(100));
    lv_obj_set_style_text_font(s_phonetic_label, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(s_phonetic_label, UI_COLOR_ACCENT, 0);
    lv_label_set_text(s_phonetic_label, "");

    /* Unrevealed prompt */
    s_prompt_label = lv_label_create(s_card);
    lv_obj_set_width(s_prompt_label, LV_PCT(100));
    lv_obj_set_flex_grow(s_prompt_label, 1);
    lv_obj_set_style_pad_top(s_prompt_label, 36, 0);
    lv_obj_set_style_text_align(s_prompt_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_prompt_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_prompt_label, UI_COLOR_TEXT_MUTED, 0);
    lv_label_set_text(s_prompt_label, "");

    /* Revealed detail wrap (scrollable if example+note is long) */
    s_reveal_wrap = lv_obj_create(s_card);
    lv_obj_remove_style_all(s_reveal_wrap);
    lv_obj_set_width(s_reveal_wrap, LV_PCT(100));
    lv_obj_set_flex_grow(s_reveal_wrap, 1);
    lv_obj_set_flex_flow(s_reveal_wrap, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_reveal_wrap, 6, 0);
    lv_obj_set_style_pad_right(s_reveal_wrap, 4, 0);
    lv_obj_add_flag(s_reveal_wrap, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_reveal_wrap, LV_DIR_VER);
    lv_obj_add_flag(s_reveal_wrap, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *div = lv_obj_create(s_reveal_wrap);
    lv_obj_remove_style_all(div);
    lv_obj_set_size(div, LV_PCT(100), 1);
    lv_obj_set_style_bg_color(div, UI_COLOR_BORDER, 0);
    lv_obj_set_style_bg_opa(div, LV_OPA_COVER, 0);
    lv_obj_set_style_margin_ver(div, 2, 0);

    s_meaning_label = lv_label_create(s_reveal_wrap);
    lv_obj_set_width(s_meaning_label, LV_PCT(100));
    lv_label_set_long_mode(s_meaning_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(s_meaning_label, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(s_meaning_label, UI_COLOR_TEXT, 0);
    lv_label_set_text(s_meaning_label, "");

    s_example_label = lv_label_create(s_reveal_wrap);
    lv_obj_set_width(s_example_label, LV_PCT(100));
    lv_label_set_long_mode(s_example_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(s_example_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_example_label, UI_COLOR_TEXT_SUB, 0);
    lv_obj_set_style_pad_top(s_example_label, 4, 0);
    lv_label_set_text(s_example_label, "");

    s_example_cn_label = lv_label_create(s_reveal_wrap);
    lv_obj_set_width(s_example_cn_label, LV_PCT(100));
    lv_label_set_long_mode(s_example_cn_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(s_example_cn_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_example_cn_label, UI_COLOR_TEXT_MUTED, 0);
    lv_label_set_text(s_example_cn_label, "");

    s_note_label = lv_label_create(s_reveal_wrap);
    lv_obj_set_width(s_note_label, LV_PCT(100));
    lv_label_set_long_mode(s_note_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(s_note_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_note_label, UI_COLOR_ACCENT, 0);
    lv_obj_set_style_pad_top(s_note_label, 4, 0);
    lv_label_set_text(s_note_label, "");

    return true;
}

/* ------------------------------------------------------------------------ */
/* Page lifecycle                                                            */
/* ------------------------------------------------------------------------ */

static lv_obj_t *header_pill_btn(lv_obj_t *parent, const char *text, lv_color_t fg,
                                 lv_event_cb_t cb, lv_obj_t **out_lbl)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_height(btn, UI_TOUCH_MIN);
    lv_obj_set_width(btn, LV_SIZE_CONTENT);
    page_style_button(btn, UI_COLOR_SURFACE, fg, true);
    lv_obj_set_style_pad_hor(btn, 14, 0);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_font(lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(lbl, fg, 0);
    lv_obj_center(lbl);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, NULL);
    if (out_lbl != NULL) {
        *out_lbl = lbl;
    }
    return btn;
}

static lv_obj_t *grade_pill_btn(lv_obj_t *parent, const char *text, lv_color_t accent,
                                bool solid, word_review_result_t grade)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_height(btn, 46);
    lv_obj_set_flex_grow(btn, 1);
    if (solid) {
        page_style_button(btn, accent, UI_COLOR_ON_PRIMARY, true);
    } else {
        page_style_button(btn, UI_COLOR_SURFACE, accent, true);
        lv_obj_set_style_border_color(btn, accent, 0);
    }
    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_font(lbl, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(lbl, solid ? UI_COLOR_ON_PRIMARY : accent, 0);
    lv_obj_center(lbl);
    lv_obj_add_event_cb(btn, grade_clicked_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)grade);
    return btn;
}

static lv_obj_t *add_stat_row(lv_obj_t *parent, const char *name, lv_obj_t **out_val)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *k = lv_label_create(row);
    lv_label_set_text(k, name);
    lv_obj_set_style_text_font(k, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(k, UI_COLOR_TEXT_MUTED, 0);

    lv_obj_t *v = lv_label_create(row);
    lv_label_set_text(v, "--");
    lv_obj_set_style_text_font(v, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(v, UI_COLOR_TEXT, 0);

    if (out_val != NULL) {
        *out_val = v;
    }
    return row;
}

static esp_err_t word_create(lv_obj_t *parent)
{
    /* Zero-scroll editorial canvas */
    lv_obj_remove_flag(parent, LV_OBJ_FLAG_SCROLLABLE);

    /* ---- Header: [Back] "单词背诵"   [词书] [朗读] [生词本] ---- */
    lv_obj_t *hdr = page_header_create(parent, "单词背诵");
    if (hdr == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_set_style_pad_column(hdr, 8, 0);

    (void)header_pill_btn(hdr, "词书: 加载中", UI_COLOR_TEXT, book_switch_cb, &s_book_btn_label);
    (void)header_pill_btn(hdr, "朗读", UI_COLOR_TEXT_SUB, speak_clicked_cb, NULL);
    s_star_btn = header_pill_btn(hdr, "☆ 生词本", UI_COLOR_TEXT_SUB,
                                 star_clicked_cb, &s_star_btn_label);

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

    /* ==== Left Column (~520 px): Flashcard + Action Bar ==== */
    lv_obj_t *left = lv_obj_create(bento);
    if (left == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(left);
    lv_obj_set_flex_grow(left, 1);
    lv_obj_set_height(left, LV_PCT(100));
    lv_obj_set_flex_flow(left, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(left, 10, 0);
    lv_obj_remove_flag(left, LV_OBJ_FLAG_SCROLLABLE);

    s_card_slot = lv_obj_create(left);
    if (s_card_slot == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(s_card_slot);
    lv_obj_set_width(s_card_slot, LV_PCT(100));
    lv_obj_set_flex_grow(s_card_slot, 1);
    lv_obj_remove_flag(s_card_slot, LV_OBJ_FLAG_SCROLLABLE);

    /* Action Bar: Reveal button (shown before flip) */
    s_reveal_btn = lv_button_create(left);
    if (s_reveal_btn != NULL) {
        lv_obj_set_width(s_reveal_btn, LV_PCT(100));
        lv_obj_set_height(s_reveal_btn, 46);
        page_style_button(s_reveal_btn, UI_COLOR_PRIMARY, UI_COLOR_ON_PRIMARY, true);
        lv_obj_t *rl = lv_label_create(s_reveal_btn);
        lv_label_set_text(rl, "查看释义");
        lv_obj_set_style_text_font(rl, ui_font(UI_FONT_BODY), 0);
        lv_obj_set_style_text_color(rl, UI_COLOR_ON_PRIMARY, 0);
        lv_obj_center(rl);
        lv_obj_add_event_cb(s_reveal_btn, card_reveal_cb, LV_EVENT_CLICKED, NULL);
    }

    /* Action Bar: 3-way grading bar (shown after flip) */
    s_grade_bar = lv_obj_create(left);
    if (s_grade_bar != NULL) {
        lv_obj_remove_style_all(s_grade_bar);
        lv_obj_set_size(s_grade_bar, LV_PCT(100), 46);
        lv_obj_set_flex_flow(s_grade_bar, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(s_grade_bar, 10, 0);
        lv_obj_remove_flag(s_grade_bar, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(s_grade_bar, LV_OBJ_FLAG_HIDDEN);

        (void)grade_pill_btn(s_grade_bar, "不认识", UI_COLOR_DANGER, false, WORD_REVIEW_UNKNOWN);
        (void)grade_pill_btn(s_grade_bar, "模糊", UI_COLOR_WARNING, false, WORD_REVIEW_FUZZY);
        (void)grade_pill_btn(s_grade_bar, "认识", UI_COLOR_SUCCESS, true, WORD_REVIEW_KNOWN);
    }

    /* ==== Right Column (240 px): Progress + Book Stats ==== */
    lv_obj_t *right = lv_obj_create(bento);
    if (right == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(right);
    lv_obj_set_width(right, 240);
    lv_obj_set_height(right, LV_PCT(100));
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(right, UI_PAGE_GAP, 0);
    lv_obj_remove_flag(right, LV_OBJ_FLAG_SCROLLABLE);

    /* Card 1: Today Progress */
    lv_obj_t *prog = lv_obj_create(right);
    if (prog == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(prog);
    lv_obj_set_width(prog, LV_PCT(100));
    lv_obj_set_height(prog, LV_SIZE_CONTENT);
    page_style_surface(prog, UI_CARD_RADIUS);
    lv_obj_set_style_pad_hor(prog, 16, 0);
    lv_obj_set_style_pad_ver(prog, 14, 0);
    lv_obj_set_style_pad_row(prog, 10, 0);
    lv_obj_set_flex_flow(prog, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(prog, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *prog_hdr = lv_obj_create(prog);
    lv_obj_remove_style_all(prog_hdr);
    lv_obj_set_width(prog_hdr, LV_PCT(100));
    lv_obj_set_height(prog_hdr, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(prog_hdr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(prog_hdr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(prog_hdr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *prog_cap = lv_label_create(prog_hdr);
    lv_label_set_text(prog_cap, "今日已学");
    lv_obj_set_style_text_font(prog_cap, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(prog_cap, UI_COLOR_TEXT_MUTED, 0);

    s_streak_pill = lv_obj_create(prog_hdr);
    lv_obj_remove_style_all(s_streak_pill);
    lv_obj_set_size(s_streak_pill, LV_SIZE_CONTENT, 22);
    lv_obj_set_style_bg_color(s_streak_pill, UI_COLOR_PILL_BG, 0);
    lv_obj_set_style_bg_opa(s_streak_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_streak_pill, 1, 0);
    lv_obj_set_style_border_color(s_streak_pill, UI_COLOR_BORDER, 0);
    lv_obj_set_style_border_opa(s_streak_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_streak_pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(s_streak_pill, 8, 0);
    lv_obj_set_flex_flow(s_streak_pill, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_streak_pill, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(s_streak_pill, LV_OBJ_FLAG_SCROLLABLE);

    s_streak_label = lv_label_create(s_streak_pill);
    lv_label_set_text(s_streak_label, "连续 0 天");
    lv_obj_set_style_text_font(s_streak_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_streak_label, UI_COLOR_TEXT_MUTED, 0);

    s_today_big = lv_label_create(prog);
    lv_label_set_text(s_today_big, "0 / 15");
    lv_obj_set_style_text_font(s_today_big, ui_font(UI_FONT_TITLE), 0);
    lv_obj_set_style_text_color(s_today_big, UI_COLOR_TEXT, 0);

    s_today_bar = lv_bar_create(prog);
    lv_obj_set_size(s_today_bar, LV_PCT(100), 6);
    lv_bar_set_range(s_today_bar, 0, 100);
    lv_bar_set_value(s_today_bar, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_today_bar, UI_COLOR_SURFACE_ALT, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_today_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(s_today_bar, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_today_bar, UI_COLOR_PRIMARY, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_today_bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(s_today_bar, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);

    /* Card 2: Stats & Queue Restart */
    lv_obj_t *stats_card = lv_obj_create(right);
    if (stats_card == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(stats_card);
    lv_obj_set_width(stats_card, LV_PCT(100));
    lv_obj_set_flex_grow(stats_card, 1);
    page_style_surface(stats_card, UI_CARD_RADIUS);
    lv_obj_set_style_pad_hor(stats_card, 16, 0);
    lv_obj_set_style_pad_ver(stats_card, 14, 0);
    lv_obj_set_style_pad_row(stats_card, 10, 0);
    lv_obj_set_flex_flow(stats_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(stats_card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *st_cap = lv_label_create(stats_card);
    lv_label_set_text(st_cap, "词库统计");
    lv_obj_set_style_text_font(st_cap, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(st_cap, UI_COLOR_TEXT_MUTED, 0);

    add_stat_row(stats_card, "待复习", &s_stat_due);
    add_stat_row(stats_card, "已掌握", &s_stat_learned);
    add_stat_row(stats_card, "生词本", &s_stat_nb);

    lv_obj_t *spacer = lv_obj_create(stats_card);
    lv_obj_remove_style_all(spacer);
    lv_obj_set_width(spacer, LV_PCT(100));
    lv_obj_set_flex_grow(spacer, 1);
    lv_obj_remove_flag(spacer, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *act_row = lv_obj_create(stats_card);
    lv_obj_remove_style_all(act_row);
    lv_obj_set_width(act_row, LV_PCT(100));
    lv_obj_set_height(act_row, 40);
    lv_obj_set_flex_flow(act_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(act_row, 8, 0);
    lv_obj_remove_flag(act_row, LV_OBJ_FLAG_SCROLLABLE);

    s_prev_btn = lv_button_create(act_row);
    if (s_prev_btn != NULL) {
        lv_obj_set_flex_grow(s_prev_btn, 1);
        lv_obj_set_height(s_prev_btn, 40);
        page_style_button(s_prev_btn, UI_COLOR_SURFACE_ALT, UI_COLOR_TEXT_SUB, true);
        lv_obj_t *pl = lv_label_create(s_prev_btn);
        lv_label_set_text(pl, "上一词");
        lv_obj_set_style_text_font(pl, ui_font(UI_FONT_SMALL), 0);
        lv_obj_set_style_text_color(pl, UI_COLOR_TEXT_SUB, 0);
        lv_obj_center(pl);
        lv_obj_add_event_cb(s_prev_btn, prev_word_clicked_cb, LV_EVENT_CLICKED, NULL);
    }

    lv_obj_t *rst_btn = lv_button_create(act_row);
    if (rst_btn != NULL) {
        lv_obj_set_flex_grow(rst_btn, 1);
        lv_obj_set_height(rst_btn, 40);
        page_style_button(rst_btn, UI_COLOR_SURFACE_ALT, UI_COLOR_TEXT_SUB, true);
        lv_obj_t *rl = lv_label_create(rst_btn);
        lv_label_set_text(rl, "重头队列");
        lv_obj_set_style_text_font(rl, ui_font(UI_FONT_SMALL), 0);
        lv_obj_set_style_text_color(rl, UI_COLOR_TEXT_SUB, 0);
        lv_obj_center(rl);
        lv_obj_add_event_cb(rst_btn, restart_clicked_cb, LV_EVENT_CLICKED, NULL);
    }

    (void)ui_event_bind(WORD_EVENT, WORD_EVENT_LOADED, UI_PAGE_WORD, 0);
    (void)ui_event_subscribe(WORD_EVENT, WORD_EVENT_CARD_PUSHED, 0, on_word_event);
    (void)ui_event_subscribe(WORD_EVENT, WORD_EVENT_BOOK_LOADING, 0, on_word_event);
    (void)ui_event_subscribe(WORD_EVENT, WORD_EVENT_LOAD_FAILED, 0, on_word_event);
    (void)ui_event_subscribe(WORD_EVENT, WORD_EVENT_BOOKS_CHANGED, 0, on_word_event);
    return ESP_OK;
}

static esp_err_t word_on_show(void)
{
    if (!content_create()) {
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
    book_picker_close();
    content_destroy();
    return ESP_OK;
}

static esp_err_t word_destroy(void)
{
    content_destroy();
    s_book_btn_label = NULL;
    s_star_btn = NULL;
    s_star_btn_label = NULL;
    s_card_slot = NULL;
    s_reveal_btn = NULL;
    s_grade_bar = NULL;
    s_streak_pill = NULL;
    s_streak_label = NULL;
    s_today_big = NULL;
    s_today_bar = NULL;
    s_stat_due = NULL;
    s_stat_learned = NULL;
    s_stat_nb = NULL;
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
