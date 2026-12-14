/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file idle_face_voice.c
 * @brief In-place standby voice overlay (7-bar audio wave + 2-line subtitle)
 *        and lock-free audio RMS envelope consumer.
 */

#include "idle_face_priv.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

#include "th_bsp.h"
#include "ui_core.h"
#include "ui_theme.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define VOICE_BAR_CNT           7
#define VOICE_AUTO_HIDE_MS      5000

typedef struct {
    lv_obj_t *panel;
    lv_obj_t *bars[VOICE_BAR_CNT];
    lv_obj_t *status_lbl;
    lv_obj_t *text_lbl;

    bool hidden;
    int32_t bar_h[VOICE_BAR_CNT];
    lv_color_t bar_color;

    /* Cross-task shared state */
    volatile uint8_t raw_level;
    float smooth_level;

    portMUX_TYPE mux;
    bool req_dirty;
    bool req_active;
    char req_status[32];
    char req_text[256];

    bool active;
    uint32_t auto_hide_at_ms;
    char cur_status[32];
    char cur_text[256];
} voice_ctx_t;

static voice_ctx_t s_voice = {
    .mux = portMUX_INITIALIZER_UNLOCKED,
};

void idle_face_set_audio_level(uint8_t level_0_100)
{
    if (level_0_100 > 100) {
        level_0_100 = 100;
    }
    s_voice.raw_level = level_0_100;
}

void idle_face_set_voice_overlay(bool active, const char *status, const char *text)
{
    portENTER_CRITICAL(&s_voice.mux);
    s_voice.req_active = active;
    if (status != NULL) {
        snprintf(s_voice.req_status, sizeof(s_voice.req_status), "%s", status);
    } else if (active) {
        s_voice.req_status[0] = '\0';
    }
    if (text != NULL) {
        snprintf(s_voice.req_text, sizeof(s_voice.req_text), "%s", text);
    } else if (active) {
        s_voice.req_text[0] = '\0';
    }
    s_voice.req_dirty = true;
    portEXIT_CRITICAL(&s_voice.mux);
}

static void overlay_click_cb(lv_event_t *e)
{
    (void)e;
    const bool was_idle = th_bsp_is_idle();
    th_bsp_idle_set_touch_wake(true);
    th_bsp_report_activity();
    if (!was_idle) {
        (void)sys_events_post(SYS_EVENT_WAKEUP, NULL, 0);
    }
    (void)ui_nav_push(UI_PAGE_AI_CHAT);
}

esp_err_t idle_face_voice_attach(lv_obj_t *canvas)
{
    if (canvas == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    lv_obj_t *panel = lv_obj_create(canvas);
    if (panel == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(panel);
    lv_obj_set_size(panel, 720, 108);
    lv_obj_align(panel, LV_ALIGN_BOTTOM_MID, 0, -10);
    lv_obj_set_style_bg_color(panel, lv_color_hex(0x101216), 0);
    lv_obj_set_style_bg_opa(panel, 210, 0);
    lv_obj_set_style_border_color(panel, lv_color_hex(0x282C34), 0);
    lv_obj_set_style_border_width(panel, 1, 0);
    lv_obj_set_style_radius(panel, 16, 0);
    lv_obj_set_style_pad_hor(panel, 20, 0);
    lv_obj_set_style_pad_ver(panel, 10, 0);
    lv_obj_add_flag(panel, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(panel, overlay_click_cb, LV_EVENT_CLICKED, NULL);
    s_voice.panel = panel;

    /* 7 soundwave vertical bars on the left of the header row */
    for (int i = 0; i < VOICE_BAR_CNT; i++) {
        lv_obj_t *b = lv_obj_create(panel);
        if (b == NULL) return ESP_ERR_NO_MEM;
        lv_obj_remove_style_all(b);
        lv_obj_set_size(b, 5, 6);
        lv_obj_set_style_bg_color(b, UI_COLOR_IDLE_FG, 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
        lv_obj_align(b, LV_ALIGN_TOP_LEFT, i * 10, 10);
        lv_obj_remove_flag(b, LV_OBJ_FLAG_CLICKABLE);
        s_voice.bars[i] = b;
        s_voice.bar_h[i] = 6;
    }

    lv_obj_t *slbl = lv_label_create(panel);
    if (slbl == NULL) return ESP_ERR_NO_MEM;
    lv_label_set_text(slbl, "");
    lv_obj_set_style_text_font(slbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(slbl, lv_color_hex(0x7AD7FF), 0);
    lv_obj_align(slbl, LV_ALIGN_TOP_LEFT, 82, 4);
    lv_obj_remove_flag(slbl, LV_OBJ_FLAG_CLICKABLE);
    s_voice.status_lbl = slbl;

    lv_obj_t *tlbl = lv_label_create(panel);
    if (tlbl == NULL) return ESP_ERR_NO_MEM;
    lv_label_set_text(tlbl, "");
    lv_obj_set_width(tlbl, 680);
    lv_label_set_long_mode(tlbl, LV_LABEL_LONG_DOT);
    lv_obj_set_style_max_height(tlbl, 54, 0);
    lv_obj_set_style_text_font(tlbl, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(tlbl, UI_COLOR_TEXT, 0);
    lv_obj_align(tlbl, LV_ALIGN_TOP_LEFT, 0, 34);
    lv_obj_remove_flag(tlbl, LV_OBJ_FLAG_CLICKABLE);
    s_voice.text_lbl = tlbl;

    s_voice.hidden = true;
    s_voice.bar_color = UI_COLOR_IDLE_FG;
    return ESP_OK;
}

void idle_face_voice_on_show(void)
{
    /* Keep any in-progress overlay synced; reset smooth level if idle. */
    if (!s_voice.active) {
        s_voice.smooth_level = 0.0f;
    }
}

void idle_face_voice_on_hide(void)
{
    s_voice.active = false;
    s_voice.auto_hide_at_ms = 0;
    s_voice.smooth_level = 0.0f;
    if (s_voice.panel != NULL && !s_voice.hidden) {
        lv_obj_add_flag(s_voice.panel, LV_OBJ_FLAG_HIDDEN);
        s_voice.hidden = true;
    }
}

void idle_face_voice_tick(uint32_t now_ms, lv_color_t fg_color)
{
    if (s_voice.panel == NULL) {
        return;
    }

    /* Smooth audio RMS level */
    const float target_lvl = (float)s_voice.raw_level / 100.0f;
    const float alpha = (target_lvl > s_voice.smooth_level) ? 0.45f : 0.20f;
    s_voice.smooth_level += (target_lvl - s_voice.smooth_level) * alpha;
    if (s_voice.smooth_level < 0.005f) {
        s_voice.smooth_level = 0.0f;
    }

    /* Consume cross-task overlay updates */
    if (s_voice.req_dirty) {
        bool want_act = false;
        char st[32] = { 0 };
        char tx[256] = { 0 };

        portENTER_CRITICAL(&s_voice.mux);
        want_act = s_voice.req_active;
        snprintf(st, sizeof(st), "%s", s_voice.req_status);
        snprintf(tx, sizeof(tx), "%s", s_voice.req_text);
        s_voice.req_dirty = false;
        portEXIT_CRITICAL(&s_voice.mux);

        if (want_act) {
            s_voice.active = true;
            s_voice.auto_hide_at_ms = 0;
        } else if (s_voice.active || tx[0] != '\0') {
            s_voice.active = false;
            s_voice.auto_hide_at_ms = now_ms + VOICE_AUTO_HIDE_MS;
        }

        if (strcmp(s_voice.cur_status, st) != 0) {
            snprintf(s_voice.cur_status, sizeof(s_voice.cur_status), "%s", st);
            lv_label_set_text(s_voice.status_lbl, s_voice.cur_status);
        }
        if (strcmp(s_voice.cur_text, tx) != 0) {
            snprintf(s_voice.cur_text, sizeof(s_voice.cur_text), "%s", tx);
            lv_label_set_text(s_voice.text_lbl, s_voice.cur_text);
        }
    }

    if (!s_voice.active && s_voice.auto_hide_at_ms != 0 &&
        (int32_t)(now_ms - s_voice.auto_hide_at_ms) >= 0) {
        s_voice.auto_hide_at_ms = 0;
    }

    const bool show = s_voice.active || (s_voice.auto_hide_at_ms != 0);
    if (s_voice.hidden != !show) {
        if (show) {
            lv_obj_remove_flag(s_voice.panel, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_voice.panel, LV_OBJ_FLAG_HIDDEN);
        }
        s_voice.hidden = !show;
    }
    if (!show) {
        return;
    }

    if (!lv_color_eq(s_voice.bar_color, fg_color)) {
        for (int i = 0; i < VOICE_BAR_CNT; i++) {
            lv_obj_set_style_bg_color(s_voice.bars[i], fg_color, 0);
        }
        s_voice.bar_color = fg_color;
    }

    const float t_s = (float)now_ms * 0.008f;
    const float amp = s_voice.active ? (0.15f + 0.85f * s_voice.smooth_level) : 0.05f;
    for (int i = 0; i < VOICE_BAR_CNT; i++) {
        const float wave = 0.5f + 0.5f * sinf(t_s + (float)i * 0.85f);
        int32_t h = (int32_t)(6.0f + 22.0f * amp * wave);
        if (h < 4) h = 4;
        if (h > 28) h = 28;
        if (s_voice.bar_h[i] != h) {
            lv_obj_set_height(s_voice.bars[i], h);
            lv_obj_align(s_voice.bars[i], LV_ALIGN_TOP_LEFT, i * 10, 14 - h / 2);
            s_voice.bar_h[i] = h;
        }
    }
}

bool idle_face_voice_is_active(void)
{
    return s_voice.active || (s_voice.auto_hide_at_ms != 0);
}

float idle_face_voice_smoothed_level(void)
{
    return s_voice.smooth_level;
}
