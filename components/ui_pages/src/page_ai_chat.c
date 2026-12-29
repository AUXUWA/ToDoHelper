/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file page_ai_chat.c
 * @brief Editorial 2-column Bento AI voice & chat workspace for 800x480 screen.
 *
 * Layout (zero-scroll 772x408 usable canvas, dark-gallery aesthetic matching
 * page_weather.c, page_calendar.c, page_todo.c, and page_word.c):
 *   - Header (44 px):
 *       [Back] "AI 对话"        [● 状态] [模型名] [新对话]
 *   - Main Bento Split (flex_grow=1, ~352 px tall):
 *       Left Chat Card (flex_grow=1, ~548 px):
 *         Scrollable transcript with crisp white user bubbles and dark hairline
 *         assistant bubbles, 40 ms throttled streaming, and on_hide bubble reclaim.
 *       Right Control Column (212 px):
 *         1. Voice & Controls Card: prominent [语音提问 / 停止录音] CTA,
 *            [键盘] + [朗读] row, and [停止生成] button.
 *         2. Quick Prompts Card: context count + 2 one-tap agent shortcuts
 *            (整理今日待办 / 开启25分专注).
 */

#include <stdio.h>
#include <string.h>

#include "ai_service.h"
#include "esp_attr.h"
#include "idle_face.h"
#include "pages_internal.h"
#include "voice_service.h"

static const char *TAG = "page_ai";

#define AI_CHAT_MAX_BUBBLES 40
#define AI_CHAT_SCROLL_MS   120
#define AI_CHAT_STREAM_MAX  2048

#define AI_CHAT_GREETING \
    "你好，我是你的桌面 AI 助手。\n" \
    "点击右侧「语音提问」、喊「你好小智」，或使用快捷指令即可开始。"

#define AI_CHAT_NEW_CONVERSATION \
    "新对话已开始，请说出或输入你的问题。"

/* Shell widgets */
static lv_obj_t *s_scroll;
static lv_obj_t *s_state_dot;
static lv_obj_t *s_state_label;
static lv_obj_t *s_model_label;
static lv_obj_t *s_ctx_label;
static lv_obj_t *s_mic_btn;
static lv_obj_t *s_mic_label;
static lv_obj_t *s_abort_btn;
static lv_obj_t *s_abort_label;
static lv_obj_t *s_input_overlay;
static lv_obj_t *s_input_area;

static bool s_waiting_reply;
static bool s_visible;
static bool s_mic_rec_ui;
static bool s_pending_voice_todo;

typedef enum {
    AI_AUDIO_ACT_NONE = 0,
    AI_AUDIO_ACT_MIC,
    AI_AUDIO_ACT_SPEAK,
} ai_audio_action_t;

static ai_audio_action_t s_pending_audio_action = AI_AUDIO_ACT_NONE;

typedef enum {
    AI_INTRO_NONE = 0,
    AI_INTRO_GREETING,
    AI_INTRO_NEW_CONVERSATION,
} ai_intro_t;

static ai_intro_t s_intro = AI_INTRO_NONE;
static EXT_RAM_BSS_ATTR char s_pending_user[AI_MESSAGE_MAX];
static int32_t s_scroll_y;

/* Stream state */
static lv_obj_t *s_stream_bubble;
static lv_obj_t *s_stream_label;
static EXT_RAM_BSS_ATTR char s_stream_text[AI_CHAT_STREAM_MAX];
static size_t s_stream_len;
static uint32_t s_last_scroll_ms;
static bool s_stream_active;
static bool s_stream_dirty;
static lv_timer_t *s_stream_timer;

static void label_set_if_diff(lv_obj_t *label, const char *text)
{
    if (label == NULL || text == NULL) {
        return;
    }
    if (strcmp(lv_label_get_text(label), text) != 0) {
        lv_label_set_text(label, text);
    }
}

/* ------------------------------------------------------------------------ */
/* Bubbles                                                                   */
/* ------------------------------------------------------------------------ */

static lv_obj_t *bubble_create(bool from_user, lv_obj_t **out_label)
{
    lv_obj_t *row = lv_obj_create(s_scroll);
    if (row == NULL) {
        return NULL;
    }
    lv_obj_remove_style_all(row);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, from_user ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *bubble = lv_obj_create(row);
    if (bubble == NULL) {
        lv_obj_delete(row);
        return NULL;
    }
    lv_obj_remove_style_all(bubble);
    lv_obj_set_width(bubble, LV_PCT(from_user ? 82 : 88));
    lv_obj_set_height(bubble, LV_SIZE_CONTENT);
    if (from_user) {
        lv_obj_set_style_bg_color(bubble, UI_COLOR_PRIMARY, 0);
        lv_obj_set_style_bg_opa(bubble, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(bubble, 0, 0);
    } else {
        lv_obj_set_style_bg_color(bubble, UI_COLOR_PILL_BG, 0);
        lv_obj_set_style_bg_opa(bubble, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(bubble, 1, 0);
        lv_obj_set_style_border_color(bubble, UI_COLOR_BORDER, 0);
        lv_obj_set_style_border_opa(bubble, LV_OPA_COVER, 0);
    }
    lv_obj_set_style_radius(bubble, 14, 0);
    lv_obj_set_style_pad_hor(bubble, 14, 0);
    lv_obj_set_style_pad_ver(bubble, 10, 0);
    lv_obj_remove_flag(bubble, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *label = lv_label_create(bubble);
    if (label == NULL) {
        lv_obj_delete(row);
        return NULL;
    }
    lv_label_set_text(label, "");
    lv_obj_set_width(label, LV_PCT(100));
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(label, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(label, from_user ? UI_COLOR_ON_PRIMARY : UI_COLOR_TEXT, 0);

    if (out_label != NULL) {
        *out_label = label;
    }
    return row;
}

static void bubble_scroll_to(lv_obj_t *bubble, bool animate)
{
    if (bubble == NULL) {
        return;
    }
    const uint32_t now = (uint32_t)sys_time_ms();
    if (animate && (now - s_last_scroll_ms) < AI_CHAT_SCROLL_MS) {
        return;
    }
    s_last_scroll_ms = now;
    lv_obj_scroll_to_view(bubble, animate ? LV_ANIM_ON : LV_ANIM_OFF);
}

static void bubble_trim(void)
{
    while (lv_obj_get_child_count(s_scroll) > AI_CHAT_MAX_BUBBLES) {
        lv_obj_t *oldest = lv_obj_get_child(s_scroll, 0);
        if (oldest == NULL || oldest == s_stream_bubble) {
            break;
        }
        lv_obj_delete(oldest);
    }
}

static void add_bubble(const char *text, bool from_user)
{
    if (s_scroll == NULL || text == NULL) {
        return;
    }
    lv_obj_t *label = NULL;
    lv_obj_t *bubble = bubble_create(from_user, &label);
    if (bubble == NULL || label == NULL) {
        return;
    }
    lv_label_set_text(label, text);
    bubble_trim();
    bubble_scroll_to(bubble, true);
}

static void bubbles_clear(void)
{
    if (s_scroll == NULL) {
        return;
    }
    uint32_t count = lv_obj_get_child_count(s_scroll);
    while (count-- > 0u) {
        lv_obj_t *child = lv_obj_get_child(s_scroll, 0);
        if (child != NULL) {
            lv_obj_delete(child);
        }
    }
    s_stream_bubble = NULL;
    s_stream_label = NULL;
}

static bool shows_text(const char *text)
{
    if (s_scroll == NULL || text == NULL) {
        return false;
    }
    const uint32_t count = lv_obj_get_child_count(s_scroll);
    for (uint32_t i = 0; i < count; i++) {
        lv_obj_t *row = lv_obj_get_child(s_scroll, i);
        if (row == NULL) continue;
        lv_obj_t *bubble = lv_obj_get_child(row, 0);
        if (bubble == NULL) continue;
        lv_obj_t *label = lv_obj_get_child(bubble, 0);
        if (label == NULL) continue;
        if (strcmp(lv_label_get_text(label), text) == 0) {
            return true;
        }
    }
    return false;
}

static void bubbles_build(void)
{
    if (s_scroll == NULL) {
        return;
    }
    bubbles_clear();

    switch (s_intro) {
    case AI_INTRO_GREETING:
        add_bubble(AI_CHAT_GREETING, false);
        break;
    case AI_INTRO_NEW_CONVERSATION:
        add_bubble(AI_CHAT_NEW_CONVERSATION, false);
        break;
    case AI_INTRO_NONE:
    default:
        break;
    }

    char last_user[AI_MESSAGE_MAX];
    last_user[0] = '\0';
    const size_t count = ai_service_history_count();
    for (size_t i = 0; i < count; i++) {
        ai_message_t msg;
        if (ai_service_history_get(i, &msg) != ESP_OK) {
            continue;
        }
        if (strcmp(msg.role, "system") == 0) {
            continue;
        }
        const bool from_user = (strcmp(msg.role, "user") == 0);
        if (from_user) {
            strlcpy(last_user, msg.content, sizeof(last_user));
        }
        add_bubble(msg.content, from_user);
    }

    if (s_pending_user[0] != '\0' && strcmp(last_user, s_pending_user) == 0) {
        s_pending_user[0] = '\0';
    } else if (s_pending_user[0] != '\0') {
        add_bubble(s_pending_user, true);
    }

    if (s_stream_active && s_stream_len > 0u && !shows_text(s_stream_text)) {
        s_stream_bubble = bubble_create(false, &s_stream_label);
        if (s_stream_bubble != NULL) {
            lv_label_set_text_static(s_stream_label, s_stream_text);
        }
    }
}

static bool chunk_ends_sentence(const char *chunk)
{
    const size_t len = strlen(chunk);
    if (len == 0u) return false;
    if (chunk[len - 1u] == '\n') return true;
    if (len >= 2u && chunk[len - 2u] == '.' && chunk[len - 1u] == ' ') return true;
    if (len >= 3u) {
        const unsigned char *p = (const unsigned char *)chunk + len - 3u;
        if (p[0] == 0xE3 && p[1] == 0x80 && p[2] == 0x82) return true;
        if (p[0] == 0xEF && p[1] == 0xBC &&
            (p[2] == 0x81 || p[2] == 0x9F || p[2] == 0x9B)) return true;
    }
    return false;
}

static void stream_flush(void)
{
    if (!s_stream_dirty || !s_visible || s_scroll == NULL) {
        return;
    }
    s_stream_dirty = false;

    if (s_stream_bubble == NULL) {
        s_stream_bubble = bubble_create(false, &s_stream_label);
        if (s_stream_bubble == NULL) {
            return;
        }
    }
    lv_label_set_text_static(s_stream_label, s_stream_text);
    bubble_trim();
    bubble_scroll_to(s_stream_bubble, true);
}

static void stream_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    stream_flush();
}

static void stream_chunk(const char *chunk)
{
    if (s_scroll == NULL || chunk == NULL) {
        return;
    }
    const char *const chunk_start = chunk;

    if (!s_stream_active) {
        s_stream_active = true;
        s_stream_len = 0;
        s_stream_text[0] = '\0';
        s_stream_bubble = NULL;
    }

    bool refresh_now = (s_stream_len == 0u);
    size_t n = strlen(chunk);
    while (n > 0u) {
        const size_t room = sizeof(s_stream_text) - 1u - s_stream_len;
        if (room == 0u) {
            stream_flush();
            if (!s_visible) {
                break;
            }
            if (s_stream_label != NULL) {
                lv_label_set_text(s_stream_label, s_stream_text);
            }
            s_stream_bubble = bubble_create(false, &s_stream_label);
            if (s_stream_bubble == NULL) {
                break;
            }
            s_stream_len = 0u;
            s_stream_text[0] = '\0';
            refresh_now = true;
            continue;
        }
        const size_t take = (n < room) ? n : room;
        memcpy(&s_stream_text[s_stream_len], chunk, take);
        s_stream_len += take;
        s_stream_text[s_stream_len] = '\0';
        chunk += take;
        n -= take;
    }

    s_stream_dirty = true;
    if (!s_visible) {
        return;
    }
    if (s_stream_timer != NULL) {
        lv_timer_resume(s_stream_timer);
    }
    if (!refresh_now && !chunk_ends_sentence(chunk_start)) {
        return;
    }
    stream_flush();
}

static void stream_finish(void)
{
    stream_flush();
    if (s_stream_timer != NULL) {
        lv_timer_pause(s_stream_timer);
    }
    if (s_stream_label != NULL && s_stream_len > 0u) {
        lv_label_set_text(s_stream_label, s_stream_text);
    }
    s_stream_bubble = NULL;
    s_stream_label = NULL;
    s_stream_len = 0;
    s_stream_text[0] = '\0';
    s_stream_active = false;
}

/* ------------------------------------------------------------------------ */
/* Status & control visual sync                                              */
/* ------------------------------------------------------------------------ */

static void render_mic_button(void)
{
    if (s_mic_btn == NULL || s_mic_label == NULL) {
        return;
    }
    const bool rec = voice_service_is_recording();
    if (rec == s_mic_rec_ui && lv_label_get_text(s_mic_label)[0] != '\0') {
        return;
    }
    s_mic_rec_ui = rec;
    if (rec) {
        page_style_button(s_mic_btn, UI_COLOR_DANGER, UI_COLOR_DANGER, true);
        label_set_if_diff(s_mic_label, "停止录音");
        lv_obj_set_style_text_color(s_mic_label, UI_COLOR_DANGER, 0);
    } else {
        page_style_button(s_mic_btn, UI_COLOR_PRIMARY, UI_COLOR_ON_PRIMARY, true);
        label_set_if_diff(s_mic_label, "语音提问");
        lv_obj_set_style_text_color(s_mic_label, UI_COLOR_ON_PRIMARY, 0);
    }
}

static void render_state(void)
{
    render_mic_button();

    const ai_state_t state = ai_service_get_state();
    const bool recording = voice_service_is_recording();
    const bool has_key = ai_service_has_api_key();

    const char *st_text = "空闲";
    lv_color_t dot_color = UI_COLOR_SUCCESS;
    if (!has_key) {
        st_text = "未配 Key";
        dot_color = UI_COLOR_WARNING;
    } else if (recording) {
        st_text = "聆听中";
        dot_color = UI_COLOR_DANGER;
    } else {
        switch (state) {
        case AI_STATE_LISTENING:   st_text = "聆听中"; dot_color = UI_COLOR_DANGER;  break;
        case AI_STATE_RECOGNIZING: st_text = "识别中"; dot_color = UI_COLOR_WARNING; break;
        case AI_STATE_THINKING:    st_text = "思考中"; dot_color = UI_COLOR_ACCENT;  break;
        case AI_STATE_SPEAKING:    st_text = "回答中"; dot_color = UI_COLOR_SUCCESS; break;
        case AI_STATE_ERROR:       st_text = "请求异常"; dot_color = UI_COLOR_DANGER; break;
        default:                   st_text = "空闲";   dot_color = UI_COLOR_SUCCESS; break;
        }
    }

    label_set_if_diff(s_state_label, st_text);
    if (s_state_dot != NULL) {
        lv_obj_set_style_bg_color(s_state_dot, dot_color, 0);
    }
    if (s_state_label != NULL) {
        lv_obj_set_style_text_color(s_state_label,
                                    (state == AI_STATE_ERROR || !has_key)
                                        ? dot_color
                                        : UI_COLOR_TEXT_SUB, 0);
    }

    label_set_if_diff(s_model_label, ai_service_get_model());

    if (s_ctx_label != NULL) {
        const size_t hist = ai_service_history_count();
        const size_t visible_msgs = (hist > 1) ? (hist - 1) : 0;
        char cbuf[24];
        snprintf(cbuf, sizeof(cbuf), "%u 条上下文", (unsigned)visible_msgs);
        label_set_if_diff(s_ctx_label, cbuf);
    }

    if (s_abort_btn != NULL && s_abort_label != NULL) {
        const bool busy = (state == AI_STATE_THINKING || state == AI_STATE_SPEAKING);
        page_style_button(s_abort_btn,
                          busy ? UI_COLOR_DANGER : UI_COLOR_SURFACE_ALT,
                          busy ? UI_COLOR_DANGER : UI_COLOR_TEXT_MUTED, true);
        lv_obj_set_style_text_color(s_abort_label,
                                    busy ? UI_COLOR_DANGER : UI_COLOR_TEXT_MUTED, 0);
    }
}

/* ------------------------------------------------------------------------ */
/* Send helper & On-screen keyboard                                          */
/* ------------------------------------------------------------------------ */

static void dispatch_user_prompt(const char *text)
{
    if (text == NULL || text[0] == '\0') {
        return;
    }
    if (s_intro != AI_INTRO_NONE && ai_service_history_count() <= 1) {
        s_intro = AI_INTRO_NONE;
        bubbles_clear();
    }
    add_bubble(text, true);
    strlcpy(s_pending_user, text, sizeof(s_pending_user));
    stream_finish();

    const esp_err_t err = ai_service_chat_async(text);
    if (err == ESP_OK) {
        s_waiting_reply = true;
    } else if (err == ESP_ERR_INVALID_STATE) {
        ui_toast("上一轮还没结束，请稍候");
    } else {
        ui_toast("发送失败：%s", esp_err_to_name(err));
    }
    render_state();
}

static void input_close(void)
{
    if (s_input_overlay != NULL) {
        lv_obj_delete(s_input_overlay);
        s_input_overlay = NULL;
        s_input_area = NULL;
    }
}

static void input_cancel_cb(lv_event_t *e)
{
    (void)e;
    input_close();
}

static void input_submit_cb(lv_event_t *e)
{
    (void)e;
    if (s_input_area == NULL) {
        return;
    }
    const char *raw = lv_textarea_get_text(s_input_area);
    if (raw == NULL || raw[0] == '\0') {
        ui_toast("请输入内容");
        return;
    }
    char copy[AI_MESSAGE_MAX];
    strlcpy(copy, raw, sizeof(copy));
    input_close();
    dispatch_user_prompt(copy);
}

static void input_open(void)
{
    if (s_input_overlay != NULL) {
        return;
    }
    s_input_overlay = lv_obj_create(lv_layer_top());
    if (s_input_overlay == NULL) {
        return;
    }
    lv_obj_remove_style_all(s_input_overlay);
    lv_obj_set_size(s_input_overlay, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_input_overlay, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_input_overlay, LV_OPA_70, 0);
    lv_obj_set_flex_flow(s_input_overlay, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_input_overlay, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(s_input_overlay, 8, 0);
    lv_obj_set_style_pad_row(s_input_overlay, 8, 0);
    lv_obj_remove_flag(s_input_overlay, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *row = lv_obj_create(s_input_overlay);
    lv_obj_remove_style_all(row);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, 8, 0);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    s_input_area = lv_textarea_create(row);
    lv_textarea_set_one_line(s_input_area, true);
    lv_textarea_set_max_length(s_input_area, AI_MESSAGE_MAX - 1);
    lv_textarea_set_placeholder_text(s_input_area, "输入问题（英文/数字；中文推荐语音或网页）");
    lv_obj_set_flex_grow(s_input_area, 1);
    lv_obj_set_style_text_font(s_input_area, ui_font(UI_FONT_BODY), 0);
    page_style_textarea(s_input_area);

    lv_obj_t *ok = lv_button_create(row);
    lv_obj_set_height(ok, UI_TOUCH_MIN);
    lv_obj_set_style_pad_hor(ok, 18, 0);
    lv_obj_t *ok_label = lv_label_create(ok);
    lv_label_set_text(ok_label, "发送");
    lv_obj_set_style_text_font(ok_label, ui_font(UI_FONT_BODY), 0);
    lv_obj_center(ok_label);
    page_style_button(ok, UI_COLOR_PRIMARY, UI_COLOR_ON_PRIMARY, true);
    lv_obj_add_event_cb(ok, input_submit_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *cancel = lv_button_create(row);
    lv_obj_set_height(cancel, UI_TOUCH_MIN);
    lv_obj_set_style_pad_hor(cancel, 18, 0);
    lv_obj_t *cancel_label = lv_label_create(cancel);
    lv_label_set_text(cancel_label, "取消");
    lv_obj_set_style_text_font(cancel_label, ui_font(UI_FONT_BODY), 0);
    lv_obj_center(cancel_label);
    page_style_button(cancel, UI_COLOR_SURFACE_ALT, UI_COLOR_TEXT, true);
    lv_obj_add_event_cb(cancel, input_cancel_cb, LV_EVENT_CLICKED, NULL);

    (void)ui_keyboard_create(s_input_overlay, s_input_area);
}

/* ------------------------------------------------------------------------ */
/* Button callbacks                                                          */
/* ------------------------------------------------------------------------ */

static void send_clicked_cb(lv_event_t *e)
{
    (void)e;
    input_open();
}

static void quick_prompt_cb(lv_event_t *e)
{
    const char *prompt = (const char *)lv_event_get_user_data(e);
    if (prompt != NULL) {
        dispatch_user_prompt(prompt);
    }
}

static void new_clicked_cb(lv_event_t *e)
{
    (void)e;
    (void)ai_service_clear_history();
    bubbles_clear();
    stream_finish();
    s_waiting_reply = false;
    s_intro = AI_INTRO_NEW_CONVERSATION;
    s_pending_user[0] = '\0';
    add_bubble(AI_CHAT_NEW_CONVERSATION, false);
    render_state();
}

static void abort_clicked_cb(lv_event_t *e)
{
    (void)e;
    (void)ai_service_abort();
    ui_toast("已请求中断");
}

static void start_mic_recording(bool for_todo)
{
    if (!voice_service_asr_configured()) {
        ui_toast("请先配置 DeepSeek API Key 或自定义 ASR 端点");
        return;
    }

    if (!voice_service_audio_ready()) {
        s_pending_audio_action = AI_AUDIO_ACT_MIC;
        const esp_err_t init_err = voice_service_ensure_audio_async();
        if (init_err != ESP_OK) {
            s_pending_audio_action = AI_AUDIO_ACT_NONE;
            ui_toast("麦克风启动失败：%s", esp_err_to_name(init_err));
            return;
        }
        ui_toast(for_todo ? "正在打开麦克风，就绪后自动开始录音…" : "正在打开麦克风，就绪后自动录音…");
        return;
    }
    if (!voice_service_microphone_available()) {
        ui_toast("这台设备没有麦克风，请用键盘或网页端提问");
        return;
    }

    const esp_err_t err = voice_service_start_record();
    if (err != ESP_OK) {
        ui_toast("录音启动失败：%s", esp_err_to_name(err));
        return;
    }
    render_state();
    ui_toast(for_todo ? "请说出要添加的待办（如：明天9点交报告）…" : "录音中…说完停顿自动结束");
}

static void start_tts_speak(void)
{
    if (!voice_service_tts_configured()) {
        ui_toast("尚未配置语音合成（TTS）端点");
        return;
    }
    const char *reply = ai_service_get_last_reply();
    if (reply == NULL || reply[0] == '\0') {
        ui_toast("还没有可朗读的回答");
        return;
    }

    if (!voice_service_audio_ready()) {
        s_pending_audio_action = AI_AUDIO_ACT_SPEAK;
        const esp_err_t init_err = voice_service_ensure_audio_async();
        if (init_err != ESP_OK) {
            s_pending_audio_action = AI_AUDIO_ACT_NONE;
            ui_toast("扬声器启动失败：%s", esp_err_to_name(init_err));
            return;
        }
        ui_toast("正在打开扬声器，就绪后自动朗读…");
        return;
    }
    if (!voice_service_speaker_available()) {
        ui_toast("这台设备没有扬声器");
        return;
    }

    const esp_err_t err = voice_service_speak_async(reply);
    if (err != ESP_OK) {
        ui_toast("朗读启动失败：%s", esp_err_to_name(err));
    }
}

void page_ai_chat_request_voice_todo(void)
{
    s_pending_voice_todo = true;
}

static void mic_clicked_cb(lv_event_t *e)
{
    (void)e;
    if (voice_service_is_recording()) {
        (void)voice_service_stop_record();
        render_state();
        ui_toast("录音已停止，正在识别…");
        return;
    }
    start_mic_recording(false);
}

static void speak_clicked_cb(lv_event_t *e)
{
    (void)e;
    start_tts_speak();
}

/* ------------------------------------------------------------------------ */
/* Voice events                                                              */
/* ------------------------------------------------------------------------ */

static esp_err_t voice_event_cb(int32_t event_id, void *data)
{
    switch (event_id) {
    case VOICE_EVENT_WAKE: {
        const bool stay_in_idle = (ui_page_current() == UI_PAGE_IDLE_FACE &&
                                   sys_config_get_bool_or(SYS_KEY_IDLE_VOICE, true));
        if (!stay_in_idle && ui_page_current() != UI_PAGE_AI_CHAT) {
            (void)ui_page_switch(UI_PAGE_AI_CHAT);
        }
        const esp_err_t err = voice_service_start_record();
        if (err != ESP_OK) {
            SYS_LOGW(TAG, "auto record after wake failed: %s", esp_err_to_name(err));
            if (stay_in_idle) {
                idle_face_set_voice_overlay(false, "小智", "麦克风启动失败");
            }
        } else if (stay_in_idle) {
            idle_face_set_voice_overlay(true, "正在聆听...", "");
            (void)idle_face_express(IDLE_FACE_LISTENING, 60000);
        }
        if (s_visible) {
            render_state();
        }
        break;
    }
    case VOICE_EVENT_RECORD_DONE: {
        const bool stay_in_idle = (ui_page_current() == UI_PAGE_IDLE_FACE &&
                                   sys_config_get_bool_or(SYS_KEY_IDLE_VOICE, true));
        if (s_visible) {
            render_state();
        }
        const voice_recording_t *rec = (const voice_recording_t *)data;
        if (rec == NULL) break;
        if (rec->count == 0) {
            if (stay_in_idle) {
                idle_face_set_voice_overlay(false, "小智", "没有采集到声音");
            } else {
                ui_toast("没有采集到声音");
            }
            break;
        }
        if (voice_service_last_peak() == 0) {
            if (stay_in_idle) {
                idle_face_set_voice_overlay(false, "小智", "麦克风没有信号");
            } else {
                ui_toast("麦克风没有信号");
            }
            break;
        }
        const esp_err_t err = voice_service_start_transcribe();
        if (err != ESP_OK) {
            if (stay_in_idle) {
                idle_face_set_voice_overlay(false, "小智", "识别启动失败");
            } else {
                ui_toast("识别启动失败：%s", esp_err_to_name(err));
            }
        } else if (stay_in_idle) {
            idle_face_set_voice_overlay(true, "思考中...", "正在识别语音...");
            (void)idle_face_express(IDLE_FACE_THINKING, 20000);
        }
        break;
    }
    case VOICE_EVENT_ASR_DONE: {
        const char *text = (const char *)data;
        const bool stay_in_idle = (ui_page_current() == UI_PAGE_IDLE_FACE &&
                                   sys_config_get_bool_or(SYS_KEY_IDLE_VOICE, true));
        if (text == NULL || text[0] == '\0') {
            if (stay_in_idle) {
                idle_face_set_voice_overlay(false, "小智", "没听清");
            } else {
                ui_toast("没听清");
            }
            break;
        }
        if (!s_visible) {
            if (stay_in_idle) {
                idle_face_set_voice_overlay(true, "思考中...", text);
                (void)ai_service_chat_async(text);
            } else {
                strlcpy(s_pending_user, text, sizeof(s_pending_user));
            }
            break;
        }
        dispatch_user_prompt(text);
        break;
    }
    case VOICE_EVENT_PLAY_DONE: {
        const esp_err_t *err = (const esp_err_t *)data;
        if (err != NULL && *err != ESP_OK) {
            ui_toast("朗读失败：%s", esp_err_to_name(*err));
        } else {
            ui_toast("朗读完成");
        }
        break;
    }
    case VOICE_EVENT_AUDIO_READY: {
        const ai_audio_action_t act = s_pending_audio_action;
        s_pending_audio_action = AI_AUDIO_ACT_NONE;
        if (act == AI_AUDIO_ACT_NONE || !s_visible) {
            break;
        }
        const esp_err_t *err = (const esp_err_t *)data;
        if (err != NULL && *err != ESP_OK) {
            ui_toast("音频硬件未就绪");
            break;
        }
        if (act == AI_AUDIO_ACT_MIC) {
            start_mic_recording(false);
        } else if (act == AI_AUDIO_ACT_SPEAK) {
            start_tts_speak();
        }
        break;
    }
    default:
        break;
    }
    return ESP_OK;
}

/* ------------------------------------------------------------------------ */
/* Page builders & lifecycle                                                 */
/* ------------------------------------------------------------------------ */

static lv_obj_t *make_header_pill(lv_obj_t *parent, bool with_dot, lv_obj_t **out_dot,
                                  lv_obj_t **out_lbl)
{
    lv_obj_t *pill = lv_obj_create(parent);
    lv_obj_remove_style_all(pill);
    lv_obj_set_size(pill, LV_SIZE_CONTENT, 30);
    lv_obj_set_style_bg_color(pill, UI_COLOR_PILL_BG, 0);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(pill, 1, 0);
    lv_obj_set_style_border_color(pill, UI_COLOR_BORDER, 0);
    lv_obj_set_style_border_opa(pill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(pill, 12, 0);
    lv_obj_set_style_pad_column(pill, 6, 0);
    lv_obj_set_flex_flow(pill, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(pill, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(pill, LV_OBJ_FLAG_SCROLLABLE);

    if (with_dot) {
        lv_obj_t *dot = lv_obj_create(pill);
        lv_obj_remove_style_all(dot);
        lv_obj_set_size(dot, 6, 6);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(dot, UI_COLOR_SUCCESS, 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        if (out_dot != NULL) *out_dot = dot;
    }
    lv_obj_t *lbl = lv_label_create(pill);
    lv_label_set_text(lbl, "");
    lv_obj_set_style_text_font(lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(lbl, UI_COLOR_TEXT_SUB, 0);
    if (out_lbl != NULL) *out_lbl = lbl;
    return pill;
}

static lv_obj_t *make_side_btn(lv_obj_t *parent, const char *text, int32_t h,
                               lv_color_t bg, lv_color_t fg, lv_event_cb_t cb,
                               const void *ud, lv_obj_t **out_lbl)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_width(btn, LV_PCT(100));
    lv_obj_set_height(btn, h);
    page_style_button(btn, bg, fg, true);
    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_font(lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(lbl, fg, 0);
    lv_obj_center(lbl);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, (void *)ud);
    if (out_lbl != NULL) *out_lbl = lbl;
    return btn;
}

static esp_err_t ai_chat_create(lv_obj_t *parent)
{
    lv_obj_remove_flag(parent, LV_OBJ_FLAG_SCROLLABLE);

    /* ---- Header: [Back] "AI 对话"   [● 状态] [模型] [新对话] ---- */
    lv_obj_t *hdr = page_header_create(parent, "AI 对话");
    if (hdr == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_set_style_pad_column(hdr, 8, 0);

    (void)make_header_pill(hdr, true, &s_state_dot, &s_state_label);
    (void)make_header_pill(hdr, false, NULL, &s_model_label);

    lv_obj_t *new_btn = lv_button_create(hdr);
    if (new_btn != NULL) {
        lv_obj_set_height(new_btn, UI_TOUCH_MIN);
        lv_obj_set_width(new_btn, LV_SIZE_CONTENT);
        page_style_button(new_btn, UI_COLOR_SURFACE, UI_COLOR_TEXT_SUB, true);
        lv_obj_set_style_pad_hor(new_btn, 14, 0);
        lv_obj_t *nl = lv_label_create(new_btn);
        lv_label_set_text(nl, "新对话");
        lv_obj_set_style_text_font(nl, ui_font(UI_FONT_SMALL), 0);
        lv_obj_set_style_text_color(nl, UI_COLOR_TEXT_SUB, 0);
        lv_obj_center(nl);
        lv_obj_add_event_cb(new_btn, new_clicked_cb, LV_EVENT_CLICKED, NULL);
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

    /* ==== Left Chat Bento Card (~548 px) ==== */
    lv_obj_t *chat_card = lv_obj_create(bento);
    if (chat_card == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(chat_card);
    lv_obj_set_flex_grow(chat_card, 1);
    lv_obj_set_height(chat_card, LV_PCT(100));
    page_style_surface(chat_card, UI_CARD_RADIUS);
    lv_obj_set_style_pad_all(chat_card, 12, 0);
    lv_obj_set_flex_flow(chat_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(chat_card, LV_OBJ_FLAG_SCROLLABLE);

    s_scroll = lv_obj_create(chat_card);
    if (s_scroll == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(s_scroll);
    lv_obj_set_width(s_scroll, LV_PCT(100));
    lv_obj_set_flex_grow(s_scroll, 1);
    lv_obj_set_flex_flow(s_scroll, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_scroll, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(s_scroll, 10, 0);
    lv_obj_set_style_pad_right(s_scroll, 4, 0);
    lv_obj_add_flag(s_scroll, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_scroll, LV_DIR_VER);

    s_intro = (ai_service_history_count() <= 1) ? AI_INTRO_GREETING : AI_INTRO_NONE;

    /* ==== Right Control Column (212 px) ==== */
    lv_obj_t *right = lv_obj_create(bento);
    if (right == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(right);
    lv_obj_set_width(right, 212);
    lv_obj_set_height(right, LV_PCT(100));
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(right, UI_PAGE_GAP, 0);
    lv_obj_remove_flag(right, LV_OBJ_FLAG_SCROLLABLE);

    /* Card 1: Voice & Action Controls */
    lv_obj_t *ctrl = lv_obj_create(right);
    if (ctrl == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(ctrl);
    lv_obj_set_width(ctrl, LV_PCT(100));
    lv_obj_set_height(ctrl, LV_SIZE_CONTENT);
    page_style_surface(ctrl, UI_CARD_RADIUS);
    lv_obj_set_style_pad_all(ctrl, 12, 0);
    lv_obj_set_style_pad_row(ctrl, 8, 0);
    lv_obj_set_flex_flow(ctrl, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(ctrl, LV_OBJ_FLAG_SCROLLABLE);

    s_mic_btn = make_side_btn(ctrl, "语音提问", 54, UI_COLOR_PRIMARY, UI_COLOR_ON_PRIMARY,
                              mic_clicked_cb, NULL, &s_mic_label);
    if (s_mic_label != NULL) {
        lv_obj_set_style_text_font(s_mic_label, ui_font(UI_FONT_BODY), 0);
    }

    lv_obj_t *mid_row = lv_obj_create(ctrl);
    lv_obj_remove_style_all(mid_row);
    lv_obj_set_width(mid_row, LV_PCT(100));
    lv_obj_set_height(mid_row, 42);
    lv_obj_set_flex_flow(mid_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(mid_row, 8, 0);
    lv_obj_remove_flag(mid_row, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *kb_btn = make_side_btn(mid_row, "键盘", 42, UI_COLOR_SURFACE_ALT, UI_COLOR_TEXT,
                                     send_clicked_cb, NULL, NULL);
    lv_obj_set_flex_grow(kb_btn, 1);
    lv_obj_t *spk_btn = make_side_btn(mid_row, "朗读", 42, UI_COLOR_SURFACE_ALT, UI_COLOR_TEXT,
                                      speak_clicked_cb, NULL, NULL);
    lv_obj_set_flex_grow(spk_btn, 1);

    s_abort_btn = make_side_btn(ctrl, "停止生成", 38, UI_COLOR_SURFACE_ALT, UI_COLOR_TEXT_MUTED,
                                abort_clicked_cb, NULL, &s_abort_label);

    /* Card 2: Quick Agent Prompts */
    lv_obj_t *quick = lv_obj_create(right);
    if (quick == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(quick);
    lv_obj_set_width(quick, LV_PCT(100));
    lv_obj_set_flex_grow(quick, 1);
    page_style_surface(quick, UI_CARD_RADIUS);
    lv_obj_set_style_pad_all(quick, 12, 0);
    lv_obj_set_style_pad_row(quick, 8, 0);
    lv_obj_set_flex_flow(quick, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(quick, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *q_hdr = lv_obj_create(quick);
    lv_obj_remove_style_all(q_hdr);
    lv_obj_set_width(q_hdr, LV_PCT(100));
    lv_obj_set_height(q_hdr, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(q_hdr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(q_hdr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(q_hdr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *q_cap = lv_label_create(q_hdr);
    lv_label_set_text(q_cap, "快捷指令");
    lv_obj_set_style_text_font(q_cap, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(q_cap, UI_COLOR_TEXT_MUTED, 0);

    s_ctx_label = lv_label_create(q_hdr);
    lv_label_set_text(s_ctx_label, "0 条上下文");
    lv_obj_set_style_text_font(s_ctx_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_ctx_label, UI_COLOR_TEXT_MUTED, 0);

    static const char *const k_prompt_todo = "帮我总结今天的未完成待办，按优先级给出安排建议";
    static const char *const k_prompt_focus = "帮我开启一个25分钟的番茄专注时钟";

    (void)make_side_btn(quick, "整理今日待办", 42, UI_COLOR_PILL_BG, UI_COLOR_TEXT_SUB,
                        quick_prompt_cb, k_prompt_todo, NULL);
    (void)make_side_btn(quick, "开启25分专注", 42, UI_COLOR_PILL_BG, UI_COLOR_TEXT_SUB,
                        quick_prompt_cb, k_prompt_focus, NULL);

    if (s_stream_timer == NULL) {
        s_stream_timer = lv_timer_create(stream_timer_cb, 40, NULL);
        if (s_stream_timer != NULL) {
            lv_timer_pause(s_stream_timer);
        }
    }

    render_state();

    (void)ui_event_bind(AI_EVENT, AI_EVENT_STATE_CHANGED, UI_PAGE_AI_CHAT, sizeof(ai_state_t));
    (void)ui_event_bind_str(AI_EVENT, AI_EVENT_REPLY_CHUNK, UI_PAGE_AI_CHAT, AI_MESSAGE_MAX);
    (void)ui_event_bind(AI_EVENT, AI_EVENT_REPLY_DONE, UI_PAGE_AI_CHAT, 0);
    (void)ui_event_bind(AI_EVENT, AI_EVENT_ERROR, UI_PAGE_AI_CHAT, sizeof(esp_err_t));

    (void)ui_event_subscribe(VOICE_EVENT, VOICE_EVENT_RECORD_DONE,
                             sizeof(voice_recording_t), voice_event_cb);
    (void)ui_event_subscribe_str(VOICE_EVENT, VOICE_EVENT_ASR_DONE, VOICE_TEXT_MAX,
                                 voice_event_cb);
    (void)ui_event_subscribe(VOICE_EVENT, VOICE_EVENT_PLAY_DONE, sizeof(esp_err_t),
                             voice_event_cb);
    (void)ui_event_subscribe(VOICE_EVENT, VOICE_EVENT_WAKE, 0, voice_event_cb);
    (void)ui_event_subscribe(VOICE_EVENT, VOICE_EVENT_AUDIO_READY, sizeof(esp_err_t),
                             voice_event_cb);

    SYS_LOGD(TAG, "ai chat 2-column Bento page built");
    return ESP_OK;
}

static esp_err_t ai_chat_on_show(void)
{
    s_visible = true;
    bubbles_build();

    if (s_scroll != NULL && s_scroll_y > 0) {
        lv_anim_delete(s_scroll, NULL);
        lv_obj_scroll_to_y(s_scroll, s_scroll_y, LV_ANIM_OFF);
    }
    if (s_stream_dirty && s_stream_active) {
        stream_flush();
    }

    render_state();
    if (s_pending_voice_todo) {
        s_pending_voice_todo = false;
        if (!voice_service_is_recording()) {
            start_mic_recording(true);
        }
    }
    return ESP_OK;
}

static esp_err_t ai_chat_on_hide(void)
{
    if (s_scroll != NULL) {
        lv_anim_delete(s_scroll, NULL);
        s_scroll_y = lv_obj_get_scroll_y(s_scroll);
    }

    bubbles_clear();
    if (s_stream_timer != NULL) {
        lv_timer_pause(s_stream_timer);
    }
    input_close();
    s_visible = false;
    return ESP_OK;
}

static esp_err_t ai_chat_on_event(int32_t event_id, void *data)
{
    switch (event_id) {
    case AI_EVENT_REPLY_CHUNK:
        if (data != NULL) {
            stream_chunk((const char *)data);
        }
        break;
    case AI_EVENT_REPLY_DONE: {
        const char *reply = ai_service_get_last_reply();
        if (s_stream_bubble == NULL && reply != NULL && s_visible &&
            !shows_text(reply)) {
            add_bubble(reply, false);
        }
        stream_finish();
        if (s_waiting_reply) {
            s_waiting_reply = false;
            if (reply != NULL) {
                ui_toast("回答完成");
            }
        }
        break;
    }
    case AI_EVENT_ERROR:
        ui_toast("AI 请求失败，请检查网络与 API Key");
        break;
    default:
        break;
    }
    if (s_visible) {
        render_state();
    }
    return ESP_OK;
}

const ui_page_t page_ai_chat = {
    .id = UI_PAGE_AI_CHAT,
    .name = "ai_chat",
    .create = ai_chat_create,
    .on_show = ai_chat_on_show,
    .on_hide = ai_chat_on_hide,
    .on_event = ai_chat_on_event,
};
