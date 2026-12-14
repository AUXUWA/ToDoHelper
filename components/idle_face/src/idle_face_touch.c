/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file idle_face_touch.c
 * @brief Interactive standby touch gestures (look-at-finger, head pat, eye poke,
 *        double-tap / swipe-up wake with 120ms confirm, edge swipe shortcuts).
 */

#include "idle_face_priv.h"

#include <math.h>
#include <stdlib.h>

#include "esp_random.h"
#include "th_bsp.h"
#include "ui_core.h"
#include "ui_theme.h"

#define TOUCH_WAKE_CONFIRM_MS       120
#define TOUCH_HINT_SHOW_MS          3500
#define TOUCH_DOUBLE_TAP_MS         380
#define TOUCH_DOUBLE_TAP_DIST_PX    80
#define TOUCH_POKE_WINDOW_MS        3000
#define TOUCH_POKE_DUR_MS           420
#define TOUCH_PAT_DUR_MS            1100

typedef struct {
    bool pressing;
    lv_point_t start_pt;
    lv_point_t cur_pt;
    lv_point_t prev_pt;
    uint32_t press_ms;
    int32_t pat_accum_x;
    bool look_engaged;

    /* Double-tap tracking */
    uint32_t last_tap_ms;
    lv_point_t last_tap_pt;

    /* Eye poke tracking */
    uint32_t poke_window_start_ms;
    uint8_t poke_count;
    int8_t poke_side;          /**< -1 none, 0 left, 1 right */
    uint32_t poke_until_ms;

    /* Head pat feedback */
    uint32_t pat_until_ms;

    /* Smooth gaze return */
    bool gaze_active;
    float gaze_dx[2];
    float gaze_dy[2];

    /* 120ms wake confirmation state */
    bool wake_pending;
    uint32_t wake_at_ms;
    ui_page_id_t wake_target_page; /**< UI_PAGE_MAX = return to pre-idle page */

    /* Pre-created hint label */
    lv_obj_t *hint_lbl;
    uint32_t hint_until_ms;
    bool hint_hidden;
    lv_opa_t hint_opa;
} touch_ctx_t;

static touch_ctx_t s_touch;

static uint32_t now_ms32(void)
{
    return (uint32_t)sys_time_ms();
}

static float clampf_local(float v, float lo, float hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static void execute_wake(ui_page_id_t target_page)
{
    const bool was_idle = th_bsp_is_idle();
    th_bsp_idle_set_touch_wake(true);
    th_bsp_report_activity();
    if (!was_idle) {
        (void)sys_events_post(SYS_EVENT_WAKEUP, NULL, 0);
    }
    if (target_page < UI_PAGE_MAX) {
        (void)ui_nav_push(target_page);
    }
}

static void schedule_wake_confirm(uint32_t now, ui_page_id_t target_page)
{
    if (s_touch.wake_pending) {
        return;
    }
    s_touch.wake_pending = true;
    s_touch.wake_at_ms = now + TOUCH_WAKE_CONFIRM_MS;
    s_touch.wake_target_page = target_page;
    idle_face_begin_wake_confirm(now);
}

static int hit_test_eye(int32_t x, int32_t y)
{
    /* Screen 800x480; eyes sit around x=277 (left) and x=523 (right), y=240+ofs. */
    const int32_t y_ofs = idle_face_ambient_y_offset();
    const int32_t cy = 240 + y_ofs;
    if (abs(y - cy) > 95) {
        return -1;
    }
    if (x >= 175 && x <= 375) {
        return 0;
    }
    if (x >= 425 && x <= 625) {
        return 1;
    }
    return -1;
}

static void update_stereo_gaze(int32_t tx, int32_t ty)
{
    const int32_t y_ofs = idle_face_ambient_y_offset();
    const float eye_cx[2] = { 277.0f, 523.0f };
    const float eye_cy = (float)(240 + y_ofs);

    for (int i = 0; i < 2; i++) {
        const float vx = (float)tx - eye_cx[i];
        const float vy = (float)ty - eye_cy;
        s_touch.gaze_dx[i] = clampf_local(vx / 180.0f, -1.0f, 1.0f);
        s_touch.gaze_dy[i] = clampf_local(vy / 150.0f, -1.0f, 1.0f);
    }
    s_touch.gaze_active = true;
}

static void canvas_touch_cb(lv_event_t *e)
{
    const lv_event_code_t code = lv_event_get_code(e);
    const idle_face_cfg_t *cfg = idle_face_cfg();
    const uint32_t now = now_ms32();

    if (!cfg->touch_interactive) {
        if (code == LV_EVENT_PRESSED) {
            execute_wake(UI_PAGE_MAX);
        }
        return;
    }

    lv_indev_t *indev = lv_indev_active();
    lv_point_t pt = s_touch.cur_pt;
    if (indev != NULL) {
        lv_indev_get_point(indev, &pt);
    }

    if (code == LV_EVENT_PRESSED) {
        s_touch.pressing = true;
        s_touch.start_pt = pt;
        s_touch.cur_pt = pt;
        s_touch.prev_pt = pt;
        s_touch.press_ms = now;
        s_touch.pat_accum_x = 0;
        s_touch.look_engaged = false;
        idle_face_clear_drowsy();
    } else if (code == LV_EVENT_PRESSING) {
        if (!s_touch.pressing) {
            return;
        }
        const int32_t dx_total = pt.x - s_touch.start_pt.x;
        const int32_t dy_total = pt.y - s_touch.start_pt.y;
        const int32_t step_dx = abs(pt.x - s_touch.prev_pt.x);
        s_touch.prev_pt = s_touch.cur_pt;
        s_touch.cur_pt = pt;

        /* Head pat zone: above eyebrows (y < 145) */
        if (pt.y < 145 && s_touch.start_pt.y < 160) {
            s_touch.pat_accum_x += step_dx;
            if (s_touch.pat_accum_x > 90) {
                s_touch.pat_until_ms = now + TOUCH_PAT_DUR_MS;
                idle_face_clear_drowsy();
            }
        }

        const int32_t dist2 = dx_total * dx_total + dy_total * dy_total;
        if (dist2 > 64 || (now - s_touch.press_ms) >= 120u) {
            s_touch.look_engaged = true;
            update_stereo_gaze(pt.x, pt.y);
            idle_face_clear_drowsy();
        }
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        if (!s_touch.pressing) {
            return;
        }
        s_touch.pressing = false;
        s_touch.look_engaged = false;

        const int32_t dx = pt.x - s_touch.start_pt.x;
        const int32_t dy = pt.y - s_touch.start_pt.y;
        const int32_t abs_dx = abs(dx);
        const int32_t abs_dy = abs(dy);
        const uint32_t dur = now - s_touch.press_ms;

        /* 1. Bottom swipe up -> 120ms wake confirm */
        if (s_touch.start_pt.y > 380 && dy < -75 && abs_dy > abs_dx) {
            schedule_wake_confirm(now, UI_PAGE_MAX);
            return;
        }

        /* 2. Horizontal edge swipe (y > 160) -> wake & jump to Todo / Focus */
        if (s_touch.start_pt.y > 160 && abs_dx > 160 && abs_dx > 2 * abs_dy) {
            const ui_page_id_t dst = (dx < 0) ? UI_PAGE_TODO : UI_PAGE_FOCUS;
            schedule_wake_confirm(now, dst);
            return;
        }

        /* 3. Short tap: check eye poke or double-tap wake */
        if (abs_dx < 26 && abs_dy < 26 && dur < 340u) {
            const int eye_hit = hit_test_eye(pt.x, pt.y);
            if (eye_hit >= 0) {
                s_touch.poke_side = (int8_t)eye_hit;
                s_touch.poke_until_ms = now + TOUCH_POKE_DUR_MS;
                idle_face_clear_drowsy();

                if (s_touch.poke_window_start_ms == 0 ||
                    (now - s_touch.poke_window_start_ms) > TOUCH_POKE_WINDOW_MS) {
                    s_touch.poke_window_start_ms = now;
                    s_touch.poke_count = 1;
                } else {
                    s_touch.poke_count++;
                }

                if (s_touch.poke_count >= 3) {
                    s_touch.poke_count = 0;
                    s_touch.poke_window_start_ms = 0;
                    idle_face_trigger_skit((esp_random() & 1u) ? SKIT_EYE_ROLL : SKIT_SNEEZE);
                }
                s_touch.last_tap_ms = 0;
                return;
            }

            /* Blank area tap: check double-tap */
            if (s_touch.last_tap_ms != 0 &&
                (now - s_touch.last_tap_ms) < TOUCH_DOUBLE_TAP_MS &&
                abs(pt.x - s_touch.last_tap_pt.x) < TOUCH_DOUBLE_TAP_DIST_PX &&
                abs(pt.y - s_touch.last_tap_pt.y) < TOUCH_DOUBLE_TAP_DIST_PX) {
                s_touch.last_tap_ms = 0;
                schedule_wake_confirm(now, UI_PAGE_MAX);
                return;
            }
            s_touch.last_tap_ms = now;
            s_touch.last_tap_pt = pt;
        }
    }
}

esp_err_t idle_face_touch_attach(lv_obj_t *canvas)
{
    if (canvas == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    lv_obj_add_flag(canvas, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(canvas, canvas_touch_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(canvas, canvas_touch_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(canvas, canvas_touch_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(canvas, canvas_touch_cb, LV_EVENT_PRESS_LOST, NULL);

    lv_obj_t *lbl = lv_label_create(canvas);
    if (lbl == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_label_set_text(lbl, "双击或上滑唤醒");
    lv_obj_set_style_text_font(lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(0x6E737D), 0);
    lv_obj_set_style_text_opa(lbl, LV_OPA_TRANSP, 0);
    lv_obj_align(lbl, LV_ALIGN_BOTTOM_MID, 0, -10);
    lv_obj_add_flag(lbl, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(lbl, LV_OBJ_FLAG_CLICKABLE);

    s_touch.hint_lbl = lbl;
    s_touch.hint_hidden = true;
    s_touch.hint_opa = LV_OPA_TRANSP;
    s_touch.poke_side = -1;
    return ESP_OK;
}

void idle_face_touch_on_show(void)
{
    const idle_face_cfg_t *cfg = idle_face_cfg();
    th_bsp_idle_set_touch_wake(!cfg->touch_interactive);

    const uint32_t now = now_ms32();
    s_touch.pressing = false;
    s_touch.look_engaged = false;
    s_touch.gaze_active = false;
    s_touch.wake_pending = false;
    s_touch.poke_side = -1;
    s_touch.poke_until_ms = 0;
    s_touch.pat_until_ms = 0;
    s_touch.last_tap_ms = 0;
    s_touch.hint_until_ms = cfg->touch_interactive ? (now + TOUCH_HINT_SHOW_MS) : 0;
}

void idle_face_touch_on_hide(void)
{
    /* Always restore normal touch-wake when leaving standby. */
    th_bsp_idle_set_touch_wake(true);
    s_touch.pressing = false;
    s_touch.look_engaged = false;
    s_touch.gaze_active = false;
    s_touch.wake_pending = false;
}

void idle_face_touch_tick(uint32_t now_ms, lv_color_t fg_color)
{
    (void)fg_color;

    if (s_touch.wake_pending && (int32_t)(now_ms - s_touch.wake_at_ms) >= 0) {
        const ui_page_id_t dst = s_touch.wake_target_page;
        s_touch.wake_pending = false;
        execute_wake(dst);
        return;
    }

    if (!s_touch.look_engaged && s_touch.gaze_active) {
        float max_rem = 0.0f;
        for (int i = 0; i < 2; i++) {
            s_touch.gaze_dx[i] *= 0.80f;
            s_touch.gaze_dy[i] *= 0.80f;
            const float ax = fabsf(s_touch.gaze_dx[i]);
            const float ay = fabsf(s_touch.gaze_dy[i]);
            if (ax > max_rem) max_rem = ax;
            if (ay > max_rem) max_rem = ay;
        }
        if (max_rem < 0.02f) {
            s_touch.gaze_active = false;
        }
    }

    if (s_touch.poke_side >= 0 && (int32_t)(now_ms - s_touch.poke_until_ms) >= 0) {
        s_touch.poke_side = -1;
    }

    /* Faint bottom hint auto fade-out */
    if (s_touch.hint_lbl != NULL) {
        lv_opa_t want_opa = LV_OPA_TRANSP;
        if (s_touch.hint_until_ms != 0 && (int32_t)(s_touch.hint_until_ms - now_ms) > 0) {
            const uint32_t rem = s_touch.hint_until_ms - now_ms;
            want_opa = (rem < 800u) ? (lv_opa_t)((rem * 120u) / 800u) : 120;
        }
        const bool want_hide = (want_opa <= 4);
        if (s_touch.hint_hidden != want_hide) {
            if (want_hide) {
                lv_obj_add_flag(s_touch.hint_lbl, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_remove_flag(s_touch.hint_lbl, LV_OBJ_FLAG_HIDDEN);
            }
            s_touch.hint_hidden = want_hide;
        }
        if (!want_hide && s_touch.hint_opa != want_opa) {
            lv_obj_set_style_text_opa(s_touch.hint_lbl, want_opa, 0);
            s_touch.hint_opa = want_opa;
        }
    }
}

bool idle_face_touch_is_active(void)
{
    const uint32_t now = now_ms32();
    return s_touch.pressing || s_touch.gaze_active || s_touch.wake_pending ||
           (s_touch.poke_side >= 0) ||
           (s_touch.pat_until_ms != 0 && (int32_t)(s_touch.pat_until_ms - now) > 0);
}

void idle_face_touch_get_gaze(bool *override, float dx[2], float dy[2])
{
    if (override != NULL) {
        *override = s_touch.gaze_active;
    }
    if (s_touch.gaze_active && dx != NULL && dy != NULL) {
        dx[0] = s_touch.gaze_dx[0];
        dx[1] = s_touch.gaze_dx[1];
        dy[0] = s_touch.gaze_dy[0];
        dy[1] = s_touch.gaze_dy[1];
    }
}

void idle_face_touch_get_nudge(float *head_x, float *head_y,
                               float *open_mul_l, float *open_mul_r,
                               bool *happy_pat)
{
    const uint32_t now = now_ms32();
    float hx = 0.0f;
    float hy = 0.0f;
    float ol = 1.0f;
    float or_ = 1.0f;
    bool pat = false;

    if (s_touch.poke_side == 0) {
        ol = 0.16f;
        hx = 14.0f;
    } else if (s_touch.poke_side == 1) {
        or_ = 0.16f;
        hx = -14.0f;
    }

    if (s_touch.pat_until_ms != 0 && (int32_t)(s_touch.pat_until_ms - now) > 0) {
        pat = true;
        hy += 5.0f * sinf((float)now * 0.010f);
    }

    if (head_x) *head_x = hx;
    if (head_y) *head_y = hy;
    if (open_mul_l) *open_mul_l = ol;
    if (open_mul_r) *open_mul_r = or_;
    if (happy_pat) *happy_pat = pat;
}
