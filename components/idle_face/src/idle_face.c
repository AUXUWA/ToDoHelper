/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "idle_face.h"
#include "idle_face_priv.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"

#include "th_bsp.h"
#include "ui_core.h"
#include "ui_theme.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static const char *TAG = "idle_face";

ESP_EVENT_DEFINE_BASE(IDLE_FACE_EVENT);

#ifndef CONFIG_TODOHELPER_IDLE_EYE_WIDTH
#define CONFIG_TODOHELPER_IDLE_EYE_WIDTH 150
#endif
#ifndef CONFIG_TODOHELPER_IDLE_EYE_HEIGHT
#define CONFIG_TODOHELPER_IDLE_EYE_HEIGHT 150
#endif
#ifndef CONFIG_TODOHELPER_IDLE_EYE_GAP
#define CONFIG_TODOHELPER_IDLE_EYE_GAP 96
#endif
#ifndef CONFIG_TODOHELPER_IDLE_LINE_WIDTH
#define CONFIG_TODOHELPER_IDLE_LINE_WIDTH 8
#endif

/** Animator period: ~30 fps, and 15 fps is acceptable for an idle screen. */
#define IDLE_FACE_TICK_MS 33

/* ------------------------------------------------------------------------- */
/* Tunables                                                                  */
/* ------------------------------------------------------------------------- */

/** Blink: interval re-rolled every time; ~22% are paired double blinks. */
#define IDLE_FACE_BLINK_MIN_MS          2200
#define IDLE_FACE_BLINK_MAX_MS          6200
#define IDLE_FACE_BLINK_DUR_MIN_MS      105
#define IDLE_FACE_BLINK_DUR_MAX_MS      160
#define IDLE_FACE_BLINK_DOUBLE_PCT      22
#define IDLE_FACE_BLINK_DOUBLE_MS       260
/** Partial (squint) blink and rare slow blink. */
#define IDLE_FACE_BLINK_PARTIAL_PCT     26
#define IDLE_FACE_BLINK_PARTIAL_MIN     0.42f
#define IDLE_FACE_BLINK_PARTIAL_SPAN    0.22f
#define IDLE_FACE_BLINK_SLOW_PCT        10
#define IDLE_FACE_BLINK_SLOW_MIN_MS     230
#define IDLE_FACE_BLINK_SLOW_MAX_MS     360
#define IDLE_FACE_BLINK_ASYM_PCT        32
#define IDLE_FACE_BLINK_ASYM_MAX        0.28f

/** 2-D look-around: pupils + gentle head follow-through. */
#define IDLE_FACE_LOOK_MIN_MS           2800
#define IDLE_FACE_LOOK_MAX_MS           7600
#define IDLE_FACE_LOOK_HOLD_MIN_MS      750
#define IDLE_FACE_LOOK_HOLD_MAX_MS      1850
#define IDLE_FACE_LOOK_GAIN             0.20f
#define IDLE_FACE_LOOK_DOUBLE_PCT       28

/** Micro-saccade: crisp small pupil jumps with per-eye arrival skew. */
#define IDLE_FACE_SACCADE_MIN_MS        1400
#define IDLE_FACE_SACCADE_MAX_MS        4200
#define IDLE_FACE_SACCADE_SKEW          0.35f
#define IDLE_FACE_SACCADE_SKEW_MIN_MS   25
#define IDLE_FACE_SACCADE_SKEW_MAX_MS   90

/** Breathing: visible organic chest-eye coupling, re-rolled each cycle. */
#define IDLE_FACE_BREATH_MIN_MS         6500
#define IDLE_FACE_BREATH_MAX_MS         11500
#define IDLE_FACE_BREATH_AMP            0.048f
#define IDLE_FACE_BREATH_EYE_DY         3.5f

#define IDLE_FACE_SYNC_PERIOD_MS        1700   /**< SYNCING pupil orbit */
#define IDLE_FACE_TALK_PERIOD_MS        580    /**< SPEAKING arc cadence */

/** Default duration for idle_face_express(). */
#define IDLE_FACE_EXPRESS_DEFAULT_MS    1600

/** Expression cross-fade duration. */
#define IDLE_FACE_XFADE_MS              380
#define IDLE_FACE_XFADE_FAST_MS         155

/** Standby enter / exit envelopes. */
#define IDLE_FACE_SLEEP_MS              950
#define IDLE_FACE_WAKE_MS               420
#define IDLE_FACE_WAKE_OVERSHOOT        0.14f

/** Pupil dilation: lively random walk. */
#define IDLE_FACE_DILATE_MIN_MS         3600
#define IDLE_FACE_DILATE_MAX_MS         8200
#define IDLE_FACE_DILATE_GAIN           0.07f
#define IDLE_FACE_PUPIL_WIDE_MIN        1.06f
#define IDLE_FACE_PUPIL_NARROW_MIN      0.88f

/** Whole-face drift + gaze follow-through (utilises the 800x480 canvas). */
#define IDLE_FACE_DRIFT_X_PX            12.0f
#define IDLE_FACE_DRIFT_Y_PX            7.0f
#define IDLE_FACE_LOOK_HEAD_X_PX        28.0f
#define IDLE_FACE_LOOK_HEAD_Y_PX        14.0f
#define IDLE_FACE_HEAD_GAIN             0.14f

/** Continuous gaze wander: mutually irrational sines so eyes never freeze. */
#define IDLE_FACE_WANDER_X              0.18f
#define IDLE_FACE_WANDER_Y              0.12f

/** Eyelid spring settle after blinking (damped overshoot). */
#define IDLE_FACE_SETTLE_OPEN           0.085f
#define IDLE_FACE_SETTLE_MS             320

/** Attention perk: reflex widen + pupil focus + brow lift. */
#define IDLE_FACE_PERK_MIN_MS           12000
#define IDLE_FACE_PERK_MAX_MS           28000
#define IDLE_FACE_PERK_MS               560
#define IDLE_FACE_PERK_OPEN             0.18f
#define IDLE_FACE_PERK_PUPIL            (-0.11f)

/** Head shake (ERROR / dizzy shake-off). */
#define IDLE_FACE_SHAKE_MS              480
#define IDLE_FACE_SHAKE_AMP_PX          20.0f

/** Drowsiness: 0 -> 1 over 2.5 minutes of no interaction, cleared by activity. */
#define IDLE_FACE_DROWSY_RISE_MS        150000
#define IDLE_FACE_DROWSY_FALL_MS        2500
#define IDLE_FACE_DROWSY_OPEN           0.14f
#define IDLE_FACE_DROWSY_EYE_DY         9.0f
#define IDLE_FACE_DROWSY_BLINK_SPEEDUP  0.35f
#define IDLE_FACE_DROWSY_BLINK_LONGER   0.60f

/** Drowsy nod: slow asymmetric fall-asleep lid drop. */
#define IDLE_FACE_NOD_MIN_DROWSY        0.55f
#define IDLE_FACE_NOD_MIN_MS            8000
#define IDLE_FACE_NOD_MAX_MS            22000
#define IDLE_FACE_NOD_DUR_MIN_MS        650
#define IDLE_FACE_NOD_DUR_MAX_MS        1050
#define IDLE_FACE_NOD_PCT               48

/** Playful mini-skit choreographer: lively autonomous performances. */
#define IDLE_FACE_SKIT_FIRST_MIN_MS     2800
#define IDLE_FACE_SKIT_FIRST_MAX_MS     5200
#define IDLE_FACE_SKIT_MIN_MS           5500
#define IDLE_FACE_SKIT_MAX_MS           12500

/** Pre-created decorative prop counts (zero runtime allocation). */
#define IDLE_FACE_SPARKLE_CNT           3
#define IDLE_FACE_ZZZ_CNT               2
#define IDLE_FACE_MOTE_CNT              3

/** Fixed local canvas boxes for vector props so point updates never shift layout. */
#define IDLE_FACE_BROW_BOX_W            128
#define IDLE_FACE_BROW_BOX_H            64
#define IDLE_FACE_SPARKLE_BOX           36
#define IDLE_FACE_ZZZ_BOX_W             40
#define IDLE_FACE_ZZZ_BOX_H             44

/* ------------------------------------------------------------------------ */
/* Effect table (requirement 11.2)                                           */
/* ------------------------------------------------------------------------ */

typedef struct {
    float open;
    float dx;
    float dy;
    float pupil;
    float arc;
    float cross;
    float eye_dy;
    float width_scale;
    float speed;      /**< cross-fade class: SPEED_FAST = snappy, else eased */
} face_params_t;

#define SPEED_FAST   0.55f
#define SPEED_NORMAL 0.22f
#define SPEED_SLOW   0.10f

static const face_params_t s_effects[IDLE_FACE_MAX] = {
    /* NORMAL     */ { 1.00f,  0.00f,  0.00f, 0.90f, 0.0f, 0.0f,   0.0f, 1.00f, SPEED_NORMAL },
    /* BLINK      */ { 0.06f,  0.00f,  0.00f, 0.00f, 0.0f, 0.0f,   0.0f, 1.35f, SPEED_FAST },
    /* LOOK_LEFT  */ { 1.00f, -0.95f,  0.00f, 1.00f, 0.0f, 0.0f,   0.0f, 1.00f, SPEED_NORMAL },
    /* LOOK_RIGHT */ { 1.00f,  0.95f,  0.00f, 1.00f, 0.0f, 0.0f,   0.0f, 1.00f, SPEED_NORMAL },
    /* HAPPY      */ { 0.56f,  0.00f,  0.00f, 0.00f, 1.0f, 0.0f, -10.0f, 1.30f, SPEED_NORMAL },
    /* SLEEPY     */ { 0.36f,  0.00f,  0.55f, 0.32f, 0.0f, 0.0f,  24.0f, 1.10f, SPEED_SLOW },
    /* ERROR      */ { 1.00f,  0.00f,  0.00f, 0.00f, 0.0f, 1.0f,   0.0f, 1.12f, SPEED_NORMAL },
    /* SYNCING    */ { 0.92f,  0.00f,  0.00f, 1.00f, 0.0f, 0.0f,   0.0f, 1.00f, SPEED_NORMAL },
    /* THINKING   */ { 0.92f,  0.15f, -0.78f, 1.00f, 0.0f, 0.0f, -12.0f, 1.00f, SPEED_NORMAL },
    /* LISTENING  */ { 1.24f,  0.00f,  0.00f, 1.00f, 0.0f, 0.0f,  -4.0f, 1.18f, SPEED_NORMAL },
    /* SPEAKING   */ { 0.78f,  0.00f,  0.00f, 0.00f, 0.85f, 0.0f, -6.0f, 1.25f, SPEED_NORMAL },
};

/* ------------------------------------------------------------------------ */
/* Playful mini-skits (internal choreographer)                               */
/* ------------------------------------------------------------------------ */

typedef struct {
    float x;
    float y;
    float radius;
    float opa;
} prop_sparkle_t;

typedef struct {
    float x;
    float y;
    float scale;
    float opa;
} prop_zzz_t;

typedef struct {
    float x;
    float y;
    float size;
    float opa;
} prop_mote_t;

typedef struct {
    float open_mul[2];
    float open_add[2];
    float width_mul[2];
    float arc[2];
    float eye_dx[2];
    float eye_dy[2];
    bool gaze_override;
    float pupil_scale[2];
    float head_x;
    float head_y;
    float head_tilt;
    float gap_delta;
    float brow_y[2];
    float brow_tilt[2];
    float brow_arch[2];
    float brow_boost[2];
    prop_sparkle_t sparkle[IDLE_FACE_SPARKLE_CNT];
    prop_zzz_t zzz[IDLE_FACE_ZZZ_CNT];
    prop_mote_t mote[IDLE_FACE_MOTE_CNT];
} skit_pose_t;

/* ------------------------------------------------------------------------ */
/* LVGL objects & dirty-check caches                                         */
/* ------------------------------------------------------------------------ */

typedef struct {
    lv_obj_t *container;
    lv_obj_t *eye[2];
    lv_obj_t *pupil[2];
    lv_obj_t *lid_top[2];
    lv_obj_t *lid_bot[2];
    lv_obj_t *cross[2][2];
    lv_obj_t *brow[2];
    lv_obj_t *sparkle[IDLE_FACE_SPARKLE_CNT][2];
    lv_obj_t *zzz[IDLE_FACE_ZZZ_CNT];
    lv_obj_t *mote[IDLE_FACE_MOTE_CNT];
    lv_timer_t *timer;
} face_objects_t;

typedef struct {
    bool valid;
    int32_t eye_w;
    int32_t eye_h;
    lv_opa_t bg_opa;
    int32_t border_width;
    lv_opa_t border_opa;
    lv_border_side_t border_side;
    int32_t radius;
    bool cross_hidden[2];
    lv_opa_t line_opa[2];
    int32_t line_width[2];
    int32_t pupil_w;
    int32_t pupil_h;
    int32_t pupil_radius;
    lv_opa_t pupil_bg_opa;
    bool pupil_hidden;
    bool lid_top_hidden;
    int32_t lid_top_y;
    int32_t lid_top_rot;
    bool lid_bot_hidden;
    int32_t lid_bot_y;
    int32_t lid_bot_rot;
    int32_t eye_ax;
    int32_t eye_ay;
    int32_t pupil_ax;
    int32_t pupil_ay;
    int32_t line_ax[2];
    int32_t line_ay[2];
} eye_style_cache_t;

typedef struct {
    bool valid;
    bool hidden;
    lv_opa_t opa;
    int32_t width;
    int32_t ax;
    int32_t ay;
    int32_t py[5];
} brow_cache_t;

typedef struct {
    bool valid;
    bool hidden;
    lv_opa_t opa;
    int32_t radius;
    int32_t ax;
    int32_t ay;
} sparkle_cache_t;

typedef struct {
    bool valid;
    bool hidden;
    lv_opa_t opa;
    int32_t hw;
    int32_t hh;
    int32_t ax;
    int32_t ay;
} zzz_cache_t;

typedef struct {
    bool valid;
    bool hidden;
    lv_opa_t opa;
    int32_t size;
    int32_t ax;
    int32_t ay;
} mote_cache_t;

typedef struct {
    face_params_t from;
    idle_face_state_t target;
    uint32_t elapsed_ms;
    uint32_t duration_ms;
} face_transition_t;

static face_objects_t s_face;
static bool s_attached;

static eye_style_cache_t s_style_cache[2];
static brow_cache_t s_brow_cache[2];
static sparkle_cache_t s_sparkle_cache[IDLE_FACE_SPARKLE_CNT];
static zzz_cache_t s_zzz_cache[IDLE_FACE_ZZZ_CNT];
static mote_cache_t s_mote_cache[IDLE_FACE_MOTE_CNT];

/** Static point buffers (LVGL lv_line keeps pointers to these). */
static lv_point_precise_t s_cross_points[2][2][2];
static lv_point_precise_t s_brow_points[2][5];
static lv_point_precise_t s_sparkle_points[IDLE_FACE_SPARKLE_CNT][2][2];
static lv_point_precise_t s_zzz_points[IDLE_FACE_ZZZ_CNT][4];

static idle_face_state_t s_state = IDLE_FACE_NORMAL;
static face_params_t s_current;
static face_transition_t s_xfade;
static float s_phase;               /**< 0..1, SYNCING orbit & SPEAKING cadence */
static uint32_t s_breath_ms;
static uint32_t s_breath_period_ms;

/* transient override (idle_face_express) */
static bool s_override_active;
static idle_face_state_t s_override_state;
static idle_face_state_t s_state_before_override;
static uint32_t s_override_until_ms;

/* auto behaviour timers */
static uint32_t s_next_blink_ms;
static uint32_t s_blink_until_ms;
static uint32_t s_next_look_ms;
static uint32_t s_look_until_ms;
static float s_look_dx;
static float s_look_dy;
static float s_look_dx_target;
static float s_look_dy_target;
static uint32_t s_next_saccade_ms;
static uint32_t s_saccade_hold_ms;
static uint32_t s_saccade_from_ms;
static float s_saccade_dx;
static float s_saccade_dy;

/* lively random-walk & smoothed head/brow channels */
static float s_pupil_scale = 1.0f;
static float s_pupil_scale_target = 1.0f;
static uint32_t s_next_dilate_ms;
static float s_head_x;
static float s_head_y;
static float s_head_tilt;
static float s_gap_delta;
static float s_brow_y_cur[2];
static float s_brow_tilt_cur[2];
static float s_brow_arch_cur[2];
static float s_brow_opa_cur[2] = { 150.0f, 150.0f };
static float s_blink_depth = 1.0f;
static float s_drowsy;

/* continuous/reflex layers */
static float s_wander_x;
static float s_wander_y;
static uint32_t s_next_perk_ms;
static uint32_t s_perk_from_ms;
static uint32_t s_settle_from_ms;
static uint32_t s_shake_from_ms;
static float s_eye_lid[2] = { 1.0f, 1.0f };

/* per-eye saccade skew + drowsy nod */
static float s_saccade_dx_eye[2];
static float s_saccade_dy_eye[2];
static uint32_t s_saccade_skew_ms;
static int s_saccade_skew_eye;
static uint32_t s_next_nod_ms;
static uint32_t s_nod_from_ms;
static uint32_t s_nod_dur_ms;

/* playful skit choreographer */
static idle_skit_t s_skit = SKIT_NONE;
static idle_skit_t s_last_skit = SKIT_NONE;
static idle_skit_t s_prev_skit = SKIT_NONE;
static uint32_t s_skit_from_ms;
static uint32_t s_skit_dur_ms;
static uint32_t s_next_skit_ms;
static int s_skit_side;             /**< 0 or 1: randomised left/right per skit */

/* standby enter/exit envelope */
static uint32_t s_motion_from_ms;
static uint32_t s_motion_dur_ms;
static float s_motion_from;
static float s_motion_to;
static bool s_motion_active;
static uint32_t s_wake_from_ms;
static bool s_wake_active;

static const uint32_t s_eye_base_w = CONFIG_TODOHELPER_IDLE_EYE_WIDTH;
static const uint32_t s_eye_base_h = CONFIG_TODOHELPER_IDLE_EYE_HEIGHT;
static const uint32_t s_eye_gap = CONFIG_TODOHELPER_IDLE_EYE_GAP;

/* Runtime configuration cache (reloaded via idle_face_reload_config()) */
static idle_face_cfg_t s_cfg = {
    .style = IDLE_STYLE_CLASSIC,
    .theme = IDLE_THEME_WHITE,
    .info_mode = IDLE_INFO_CLOCK,
    .touch_interactive = true,
    .mood = IDLE_MOOD_NORMAL,
    .voice_in_place = true,
    .hide_time = false,
};
static volatile bool s_cfg_dirty = true;
static uint32_t s_timer_period_ms = IDLE_FACE_TICK_MS;
static bool s_fg_valid;
static lv_color_t s_fg_color;
static bool s_wake_confirm_active;
static uint32_t s_wake_confirm_from_ms;

/* ------------------------------------------------------------------------ */
/* Math & random helpers                                                     */
/* ------------------------------------------------------------------------ */

static uint32_t now_ms32(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static uint32_t rand_between(uint32_t lo, uint32_t hi)
{
    if (hi <= lo) {
        return lo;
    }
    return lo + (esp_random() % (hi - lo));
}

static float clampf(float v, float lo, float hi)
{
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

static float smoothstep01(float t)
{
    t = clampf(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

/** Smooth 0->1->0 pulse over [t0, t1] with soft edges. */
static float pulse_env(float t, float t0, float t1, float edge)
{
    if (t <= t0 || t >= t1) {
        return 0.0f;
    }
    const float in = (edge > 0.0f) ? smoothstep01((t - t0) / edge) : 1.0f;
    const float out = (edge > 0.0f) ? smoothstep01((t1 - t) / edge) : 1.0f;
    return in * out;
}

static float xfade_value(float from, float to, float t, float snap)
{
    const float delta = to - from;
    if (delta < 0.0f ? -delta < snap : delta < snap) {
        return to;
    }
    return from + delta * t;
}

static float ui_scale(void)
{
    return (float)s_eye_base_w / 150.0f;
}

static uint32_t xfade_duration_for(const face_params_t *p)
{
    return (p->speed >= SPEED_FAST) ? IDLE_FACE_XFADE_FAST_MS : IDLE_FACE_XFADE_MS;
}

static const face_params_t *params_for(idle_face_state_t state)
{
    if (state >= IDLE_FACE_MAX) {
        state = IDLE_FACE_NORMAL;
    }
    return &s_effects[state];
}

static idle_face_state_t effective_state(void);

/* ------------------------------------------------------------------------ */
/* Expression cross-fade & bounded motion envelopes                          */
/* ------------------------------------------------------------------------ */

static void begin_xfade(idle_face_state_t target)
{
    s_xfade.from = s_current;
    s_xfade.target = target;
    s_xfade.elapsed_ms = 0;
    s_xfade.duration_ms = xfade_duration_for(params_for(target));
}

static void schedule_breath(uint32_t now)
{
    (void)now;
    s_breath_period_ms = rand_between(IDLE_FACE_BREATH_MIN_MS, IDLE_FACE_BREATH_MAX_MS);
}

static void begin_motion(uint32_t now, uint32_t duration_ms, float from, float to)
{
    s_motion_from_ms = now;
    s_motion_dur_ms = duration_ms;
    s_motion_from = from;
    s_motion_to = to;
    s_motion_active = true;
}

static float motion_env(uint32_t now)
{
    if (!s_motion_active) {
        return 1.0f;
    }
    const uint32_t elapsed = now - s_motion_from_ms;
    if (elapsed >= s_motion_dur_ms) {
        s_motion_active = false;
        return s_motion_to;
    }
    const float t = (float)elapsed / (float)s_motion_dur_ms;
    return s_motion_from + (s_motion_to - s_motion_from) * smoothstep01(t);
}

static float wake_env(uint32_t now)
{
    if (!s_wake_active) {
        return 0.0f;
    }
    const uint32_t elapsed = now - s_wake_from_ms;
    if (elapsed >= IDLE_FACE_WAKE_MS) {
        s_wake_active = false;
        return 0.0f;
    }
    const float t = (float)elapsed / (float)IDLE_FACE_WAKE_MS;
    return IDLE_FACE_WAKE_OVERSHOOT * sinf(t * (float)M_PI);
}

/** Damped spring overshoot right after a blink re-opens. */
static float settle_env(uint32_t now)
{
    if (s_settle_from_ms == 0) {
        return 0.0f;
    }
    const uint32_t elapsed = now - s_settle_from_ms;
    if (elapsed >= IDLE_FACE_SETTLE_MS) {
        s_settle_from_ms = 0;
        return 0.0f;
    }
    const float t = (float)elapsed / (float)IDLE_FACE_SETTLE_MS;
    const float fade = 1.0f - t;
    return IDLE_FACE_SETTLE_OPEN * sinf(t * 2.2f * (float)M_PI) * fade * fade;
}

/** Attention perk: eyes widen + pupils focus + brows lift briefly. */
static float perk_env(uint32_t now)
{
    if (s_perk_from_ms == 0) {
        return 0.0f;
    }
    const uint32_t elapsed = now - s_perk_from_ms;
    if (elapsed >= IDLE_FACE_PERK_MS) {
        s_perk_from_ms = 0;
        return 0.0f;
    }
    const float t = (float)elapsed / (float)IDLE_FACE_PERK_MS;
    return IDLE_FACE_PERK_OPEN * sinf(t * (float)M_PI);
}

static bool perk_running(void)
{
    return s_perk_from_ms != 0;
}

/** Fast damped horizontal shake (ERROR / dizzy shake-off). */
static float shake_env(uint32_t now)
{
    if (s_shake_from_ms == 0) {
        return 0.0f;
    }
    const uint32_t elapsed = now - s_shake_from_ms;
    if (elapsed >= IDLE_FACE_SHAKE_MS) {
        s_shake_from_ms = 0;
        return 0.0f;
    }
    const float t = (float)elapsed / (float)IDLE_FACE_SHAKE_MS;
    const float damp = (1.0f - t) * (1.0f - t);
    return IDLE_FACE_SHAKE_AMP_PX * sinf(t * 5.0f * (float)M_PI) * damp;
}

/** Drowsy nod: asymmetric fall-asleep lid drop (35% drop, 65% slow lift). */
static float nod_env(uint32_t now)
{
    if (s_nod_from_ms == 0) {
        return 0.0f;
    }
    const uint32_t elapsed = now - s_nod_from_ms;
    if (elapsed >= s_nod_dur_ms) {
        s_nod_from_ms = 0;
        return 0.0f;
    }

    const float t = (float)elapsed / (float)s_nod_dur_ms;
    const float fall_end = 0.35f;
    if (t < fall_end) {
        return smoothstep01(t / fall_end);
    }
    return 1.0f - smoothstep01((t - fall_end) / (1.0f - fall_end));
}

static bool nod_running(void)
{
    return s_nod_from_ms != 0;
}

static void update_xfade(uint32_t dt_ms)
{
    s_xfade.elapsed_ms += dt_ms;
    const float t = (s_xfade.duration_ms == 0)
                        ? 1.0f
                        : smoothstep01((float)s_xfade.elapsed_ms / (float)s_xfade.duration_ms);

    const face_params_t *to = params_for(s_xfade.target);
    const face_params_t *from = &s_xfade.from;

    s_current.open = xfade_value(from->open, to->open, t, 0.004f);
    s_current.dx = xfade_value(from->dx, to->dx, t, 0.004f);
    s_current.dy = xfade_value(from->dy, to->dy, t, 0.004f);
    s_current.pupil = xfade_value(from->pupil, to->pupil, t, 0.004f);
    s_current.arc = xfade_value(from->arc, to->arc, t, 0.004f);
    s_current.cross = xfade_value(from->cross, to->cross, t, 0.004f);
    s_current.eye_dy = xfade_value(from->eye_dy, to->eye_dy, t, 0.2f);
    s_current.width_scale = xfade_value(from->width_scale, to->width_scale, t, 0.004f);
    s_current.speed = to->speed;

    if (s_xfade.elapsed_ms >= s_xfade.duration_ms) {
        s_current = *to;
    }
}

/* ------------------------------------------------------------------------ */
/* Playful mini-skit choreography                                            */
/* ------------------------------------------------------------------------ */

static void skit_pose_init(skit_pose_t *p)
{
    memset(p, 0, sizeof(*p));
    p->open_mul[0] = 1.0f;
    p->open_mul[1] = 1.0f;
    p->width_mul[0] = 1.0f;
    p->width_mul[1] = 1.0f;
    p->pupil_scale[0] = 1.0f;
    p->pupil_scale[1] = 1.0f;
}

/** Firefly curve in canvas-centred pixels (before ui_scale). */
static void firefly_pos(float t, float dir, float *out_x, float *out_y)
{
    const float exit_boost = (t > 0.82f) ? ((t - 0.82f) / 0.18f) : 0.0f;
    const float fx = dir * (245.0f * cosf(t * 2.25f * (float)M_PI) + 120.0f * exit_boost);
    const float fy = -92.0f * sinf(t * 3.10f * (float)M_PI) - 22.0f - 75.0f * exit_boost;
    *out_x = fx;
    *out_y = fy;
}

/** Evaluate the active playful mini-skit into @p p. */
static void eval_active_skit(uint32_t now, skit_pose_t *p)
{
    skit_pose_init(p);
    if (s_skit == SKIT_NONE || s_skit_dur_ms == 0) {
        return;
    }

    const uint32_t elapsed = now - s_skit_from_ms;
    if (elapsed >= s_skit_dur_ms) {
        s_skit = SKIT_NONE;
        return;
    }

    const float t = (float)elapsed / (float)s_skit_dur_ms;
    const int side = s_skit_side & 1;       /* 0 = left, 1 = right */
    const int other = 1 - side;
    const float dir = (side == 0) ? -1.0f : 1.0f;
    const float sc = ui_scale();

    switch (s_skit) {
    case SKIT_WINK: {
        /* 0..0.16 anticipation widen, 0.16..0.78 cheeky wink + star, 0.78..1.00 spring open */
        const float env = pulse_env(t, 0.0f, 1.0f, 0.14f);
        const float wink = pulse_env(t, 0.14f, 0.82f, 0.11f);
        const float antic = pulse_env(t, 0.0f, 0.20f, 0.08f);

        p->open_add[side] = 0.09f * antic;
        p->open_mul[side] = 1.0f - 0.42f * wink;
        p->arc[side] = (wink > 0.35f) ? 1.0f : 0.0f;

        p->open_mul[other] = 1.0f + 0.12f * wink;
        p->pupil_scale[other] = 1.0f + 0.10f * wink;
        p->gaze_override = true;
        p->eye_dx[other] = dir * 0.25f * wink;
        p->eye_dy[other] = -0.10f * wink;

        p->head_x = dir * 16.0f * env;
        p->head_y = -6.0f * wink;
        p->head_tilt = -dir * 10.0f * env;

        p->brow_y[side] = -14.0f * wink;
        p->brow_arch[side] = 0.85f * wink;
        p->brow_boost[side] = wink;
        p->brow_y[other] = -8.0f * wink;
        p->brow_arch[other] = 0.35f * wink;
        p->brow_boost[other] = 0.6f * wink;

        /* Crisp 4-point star twinkling outside the winking eye */
        const float sp = pulse_env(t, 0.22f, 0.84f, 0.14f);
        if (sp > 0.02f) {
            const float tw = 0.75f + 0.25f * sinf(t * 14.0f * (float)M_PI);
            p->sparkle[0].x = dir * 235.0f * sc;
            p->sparkle[0].y = (-42.0f - 14.0f * (t - 0.22f)) * sc;
            p->sparkle[0].radius = (5.0f + 10.0f * sp * tw) * sc;
            p->sparkle[0].opa = sp;
        }
        break;
    }

    case SKIT_CURIOUS_TILT: {
        /* Puppy head-tilt + asymmetrical o_O brow raise + floating curiosity dots */
        const float env = pulse_env(t, 0.0f, 1.0f, 0.16f);
        const float peek = sinf(t * 2.0f * (float)M_PI);

        p->head_tilt = dir * 18.0f * env;
        p->head_x = dir * 22.0f * env;
        p->head_y = -6.0f * env;
        p->gap_delta = -6.0f * env;

        /* High side opens wide with arched brow; low side squints with flat brow */
        p->open_mul[side] = 1.0f + 0.18f * env;
        p->open_mul[other] = 1.0f - 0.28f * env;
        p->pupil_scale[side] = 1.0f + 0.08f * env;
        p->pupil_scale[other] = 1.0f - 0.08f * env;

        p->gaze_override = true;
        p->eye_dx[0] = clampf(dir * 0.45f * env + 0.22f * peek * env, -1.0f, 1.0f);
        p->eye_dx[1] = p->eye_dx[0];
        p->eye_dy[0] = -0.22f * env;
        p->eye_dy[1] = -0.22f * env;

        p->brow_y[side] = -22.0f * env;
        p->brow_arch[side] = 0.90f * env;
        p->brow_tilt[side] = -0.25f * env;
        p->brow_boost[side] = env;

        p->brow_y[other] = 10.0f * env;
        p->brow_arch[other] = -0.30f * env;
        p->brow_tilt[other] = 0.45f * env;
        p->brow_boost[other] = env;

        /* Three small curiosity dots rising above the raised brow */
        for (int m = 0; m < 3; m++) {
            const float start = 0.12f + (float)m * 0.10f;
            const float mp = pulse_env(t, start, 0.88f, 0.12f);
            if (mp > 0.02f) {
                const float bob = sinf((t * 4.0f + (float)m * 0.7f) * (float)M_PI) * 4.0f;
                p->mote[m].x = dir * (165.0f + (float)m * 24.0f) * sc;
                p->mote[m].y = (-118.0f - (float)m * 16.0f + bob) * sc;
                p->mote[m].size = (6.0f + (float)m * 2.5f) * sc;
                p->mote[m].opa = mp * 0.85f;
            }
        }
        break;
    }

    case SKIT_CHASE_FLY: {
        /* A glowing firefly zips around the screen; both eyes track it in stereo! */
        const float fly_opa = pulse_env(t, 0.0f, 0.90f, 0.10f);
        float fx = 0.0f, fy = 0.0f;
        firefly_pos(t, dir, &fx, &fy);

        const float base_eye_x = (float)(s_eye_gap / 2 + s_eye_base_w / 2);
        p->head_x = clampf(fx * 0.16f, -42.0f, 42.0f) * fly_opa;
        p->head_y = clampf(fy * 0.15f, -24.0f, 24.0f) * fly_opa;
        p->head_tilt = clampf(fx * 0.035f, -10.0f, 10.0f) * fly_opa;

        p->gaze_override = true;
        for (int i = 0; i < 2; i++) {
            const float ex = ((i == 0) ? -base_eye_x : base_eye_x) + p->head_x * sc;
            const float ey = p->head_y * sc;
            const float vx = fx * sc - ex;
            const float vy = fy * sc - ey;
            const float dist = sqrtf(vx * vx + vy * vy) + 46.0f * sc;
            p->eye_dx[i] = clampf((vx / dist) * 1.18f, -1.0f, 1.0f) * fly_opa;
            p->eye_dy[i] = clampf((vy / dist) * 1.18f, -1.0f, 1.0f) * fly_opa;
            p->open_mul[i] = 1.0f + 0.12f * fly_opa;
            p->pupil_scale[i] = 1.0f - 0.08f * fly_opa;
            p->brow_y[i] = -12.0f * fly_opa + clampf(vy * 0.06f, -8.0f, 6.0f) * fly_opa;
            p->brow_arch[i] = 0.50f * fly_opa;
            p->brow_boost[i] = fly_opa;
        }

        /* Head mote + 2 fading comet-tail motes */
        static const float k_lag[3] = { 0.000f, 0.030f, 0.062f };
        static const float k_sz[3] = { 14.0f, 10.0f, 7.0f };
        static const float k_op[3] = { 1.00f, 0.58f, 0.28f };
        for (int m = 0; m < 3; m++) {
            const float tm = t - k_lag[m];
            if (tm > 0.0f && tm < 0.92f) {
                float mx = 0.0f, my = 0.0f;
                firefly_pos(tm, dir, &mx, &my);
                const float mo = pulse_env(tm, 0.0f, 0.90f, 0.09f) * k_op[m];
                const float shimmer = (m == 0) ? (0.88f + 0.12f * sinf(t * 28.0f * (float)M_PI)) : 1.0f;
                p->mote[m].x = mx * sc;
                p->mote[m].y = my * sc;
                p->mote[m].size = k_sz[m] * shimmer * sc;
                p->mote[m].opa = mo;
            }
        }

        /* Tiny vanishing sparkle when the firefly darts away */
        const float pop = pulse_env(t, 0.80f, 0.98f, 0.06f);
        if (pop > 0.02f) {
            float px = 0.0f, py = 0.0f;
            firefly_pos(0.86f, dir, &px, &py);
            p->sparkle[0].x = px * sc;
            p->sparkle[0].y = py * sc;
            p->sparkle[0].radius = (4.0f + 9.0f * pop) * sc;
            p->sparkle[0].opa = pop;
        }
        break;
    }

    case SKIT_GIGGLE: {
        /* 3 rhythmic joyful hops with smiling ^ ^ arcs & twinkling stars */
        const float env = pulse_env(t, 0.0f, 1.0f, 0.14f);
        const float hop = fabsf(sinf(t * 3.0f * (float)M_PI));
        const float arc_on = (env > 0.30f) ? 1.0f : 0.0f;

        for (int i = 0; i < 2; i++) {
            p->arc[i] = arc_on;
            p->open_mul[i] = 0.56f + 0.16f * hop;
            p->width_mul[i] = 1.0f + 0.08f * (1.0f - hop) * env;
            p->brow_y[i] = (-14.0f - 8.0f * hop) * env;
            p->brow_arch[i] = (0.75f + 0.25f * hop) * env;
            p->brow_boost[i] = env;
        }
        p->head_y = (-8.0f - 18.0f * hop) * env;
        p->head_x = 10.0f * sinf(t * 3.0f * (float)M_PI) * env;
        p->head_tilt = 7.0f * sinf(t * 3.0f * (float)M_PI) * env;

        /* 3 staggered stars popping around the face */
        static const float k_sx[3] = { -240.0f, 240.0f, 0.0f };
        static const float k_sy[3] = { -72.0f, -64.0f, -142.0f };
        for (int s = 0; s < 3; s++) {
            const float st = 0.10f + (float)s * 0.12f;
            const float sp = pulse_env(t, st, 0.92f, 0.14f);
            if (sp > 0.02f) {
                const float tw = 0.65f + 0.35f * sinf((t * 10.0f + (float)s * 1.1f) * (float)M_PI);
                p->sparkle[s].x = k_sx[s] * sc;
                p->sparkle[s].y = (k_sy[s] - 18.0f * t) * sc;
                p->sparkle[s].radius = (5.0f + 9.0f * sp * tw) * sc;
                p->sparkle[s].opa = sp;
            }
        }
        break;
    }

    case SKIT_PEEK_SCAN: {
        /* Sneaky peek to one side -> quick double-take -> inspect other side -> return */
        float look_x = 0.0f;
        float squint = 0.0f;
        float wide = 0.0f;
        if (t < 0.42f) {
            const float e = pulse_env(t, 0.0f, 0.42f, 0.12f);
            look_x = dir * e;
            squint = e;
        } else if (t < 0.88f) {
            const float e = pulse_env(t, 0.42f, 0.88f, 0.10f);
            look_x = -dir * 0.92f * e;
            wide = e;
        }

        p->head_x = look_x * 54.0f;
        p->head_y = -6.0f * wide + 5.0f * squint;
        p->head_tilt = look_x * 8.0f;
        p->gaze_override = true;

        for (int i = 0; i < 2; i++) {
            p->eye_dx[i] = clampf(look_x * 0.92f, -1.0f, 1.0f);
            p->eye_dy[i] = 0.08f * squint - 0.12f * wide;
            p->open_mul[i] = 1.0f - 0.24f * squint + 0.14f * wide;
            p->brow_y[i] = 6.0f * squint - 14.0f * wide;
            p->brow_tilt[i] = 0.40f * squint;
            p->brow_arch[i] = 0.65f * wide;
            p->brow_boost[i] = clampf(squint + wide, 0.0f, 1.0f);
        }
        break;
    }

    case SKIT_SNEEZE: {
        /* 0..0.46 trembling build-up -> 0.46..0.64 ACHOO! -> 0.64..1.00 startled recovery */
        if (t < 0.46f) {
            const float u = smoothstep01(t / 0.46f);
            const float shiver = sinf(t * 48.0f * (float)M_PI) * 3.5f * u;
            p->head_x = shiver;
            p->head_y = -24.0f * u;
            p->gap_delta = -10.0f * u;
            for (int i = 0; i < 2; i++) {
                p->open_mul[i] = 1.0f - 0.48f * u;
                p->width_mul[i] = 1.0f + 0.08f * u;
                p->brow_y[i] = 12.0f * u;
                p->brow_tilt[i] = 0.85f * u;
                p->brow_arch[i] = -0.35f * u;
                p->brow_boost[i] = u;
            }
        } else if (t < 0.65f) {
            const float u = (t - 0.46f) / 0.19f;
            const float slam = sinf(u * (float)M_PI);
            p->head_y = -24.0f * (1.0f - smoothstep01(u * 2.0f)) + 34.0f * slam;
            for (int i = 0; i < 2; i++) {
                p->open_mul[i] = clampf(0.10f + 0.40f * (1.0f - slam), 0.06f, 1.0f);
                p->width_mul[i] = 1.0f + 0.18f * slam;
                p->brow_y[i] = 16.0f * slam;
                p->brow_tilt[i] = 0.95f * slam;
                p->brow_boost[i] = 1.0f;
            }
            /* Cartoon burst sparkles flying outward on ACHOO! */
            const float burst = pulse_env(u, 0.08f, 0.95f, 0.18f);
            if (burst > 0.02f) {
                for (int s = 0; s < 2; s++) {
                    const float sd = (s == 0) ? -1.0f : 1.0f;
                    p->sparkle[s].x = sd * (190.0f + 65.0f * u) * sc;
                    p->sparkle[s].y = (35.0f + 35.0f * u) * sc;
                    p->sparkle[s].radius = (5.0f + 8.0f * burst) * sc;
                    p->sparkle[s].opa = burst;
                }
            }
        } else {
            const float u = (t - 0.65f) / 0.35f;
            const float startled = pulse_env(u, 0.0f, 1.0f, 0.22f);
            p->head_y = -10.0f * startled;
            for (int i = 0; i < 2; i++) {
                p->open_mul[i] = 1.0f + 0.20f * startled;
                p->pupil_scale[i] = 1.0f - 0.12f * startled;
                p->brow_y[i] = -20.0f * startled;
                p->brow_arch[i] = 0.85f * startled;
                p->brow_boost[i] = startled;
            }
        }
        break;
    }

    case SKIT_EYE_ROLL: {
        /* 0..0.74 playful circular eye-roll -> 0.74..1.00 quick dizzy shake-off */
        if (t < 0.74f) {
            const float u = t / 0.74f;
            const float env = pulse_env(u, 0.0f, 1.0f, 0.15f);
            const float ang = dir * u * 3.0f * (float)M_PI;
            p->gaze_override = true;
            for (int i = 0; i < 2; i++) {
                const float phase_off = (i == 1) ? 0.35f : 0.0f;
                p->eye_dx[i] = 0.86f * cosf(ang + phase_off) * env;
                p->eye_dy[i] = 0.82f * sinf(ang + phase_off) * env;
                p->brow_y[i] = -10.0f * env + 6.0f * sinf(ang + (float)i * (float)M_PI) * env;
                p->brow_arch[i] = 0.45f * env;
                p->brow_boost[i] = env;
            }
            p->head_x = 16.0f * cosf(ang) * env;
            p->head_y = 10.0f * sinf(ang) * env;
            p->head_tilt = 9.0f * cosf(ang) * env;
        } else {
            const float u = (t - 0.74f) / 0.26f;
            const float damp = (1.0f - u) * (1.0f - u);
            p->head_x = 22.0f * sinf(u * 4.5f * (float)M_PI) * damp;
            const float blink = pulse_env(u, 0.20f, 0.72f, 0.18f);
            for (int i = 0; i < 2; i++) {
                p->open_mul[i] = 1.0f - 0.82f * blink;
                p->width_mul[i] = 1.0f + 0.12f * blink;
            }
        }
        break;
    }

    case SKIT_STARRY_JOY: {
        /* Big shining admiring eyes + 3 twinkling 4-point corner stars */
        const float env = pulse_env(t, 0.0f, 1.0f, 0.16f);
        const float pulse = 0.5f + 0.5f * sinf(t * 4.0f * (float)M_PI);

        p->head_y = (-10.0f - 5.0f * pulse) * env;
        p->head_tilt = 7.0f * sinf(t * 2.0f * (float)M_PI) * env;
        p->gaze_override = true;

        for (int i = 0; i < 2; i++) {
            p->open_mul[i] = 1.0f + (0.16f + 0.05f * pulse) * env;
            p->pupil_scale[i] = 1.0f + (0.18f + 0.06f * pulse) * env;
            p->eye_dx[i] = 0.08f * sinf(t * 2.0f * (float)M_PI) * env;
            p->eye_dy[i] = -0.18f * env;
            p->brow_y[i] = (-16.0f - 4.0f * pulse) * env;
            p->brow_arch[i] = 0.80f * env;
            p->brow_boost[i] = env;
        }

        static const float k_x[3] = { -232.0f, 232.0f, 206.0f };
        static const float k_y[3] = { -66.0f, -72.0f, 52.0f };
        for (int s = 0; s < 3; s++) {
            const float sp = pulse_env(t, 0.08f + 0.06f * (float)s, 0.94f, 0.14f);
            if (sp > 0.02f) {
                const float tw = 0.45f + 0.55f * fabsf(sinf((t * 5.5f + (float)s * 0.7f) * (float)M_PI));
                p->sparkle[s].x = k_x[s] * sc;
                p->sparkle[s].y = k_y[s] * sc;
                p->sparkle[s].radius = (4.0f + 11.0f * tw) * sp * sc;
                p->sparkle[s].opa = sp * (0.5f + 0.5f * tw);
            }
        }
        break;
    }

    case SKIT_EUREKA: {
        /* 0..0.52 pondering tilt + thought dots -> 0.52..0.76 AHA! flash -> 0.76..1.00 proud smile */
        if (t < 0.52f) {
            const float u = t / 0.52f;
            const float env = pulse_env(u, 0.0f, 1.0f, 0.18f);
            p->head_tilt = dir * 12.0f * env;
            p->head_x = dir * 14.0f * env;
            p->gaze_override = true;
            for (int i = 0; i < 2; i++) {
                p->eye_dx[i] = dir * 0.55f * env;
                p->eye_dy[i] = -0.72f * env;
                p->open_mul[i] = 1.0f - 0.10f * env;
                p->brow_y[i] = (i == side ? -14.0f : 6.0f) * env;
                p->brow_arch[i] = (i == side ? 0.65f : -0.20f) * env;
                p->brow_tilt[i] = (i == side ? 0.0f : 0.35f) * env;
                p->brow_boost[i] = env;
            }
            for (int m = 0; m < 3; m++) {
                const float mp = pulse_env(u, 0.12f + (float)m * 0.14f, 0.96f, 0.14f);
                if (mp > 0.02f) {
                    p->mote[m].x = dir * (170.0f + (float)m * 22.0f) * sc;
                    p->mote[m].y = (-104.0f - (float)m * 22.0f) * sc;
                    p->mote[m].size = (6.0f + (float)m * 3.0f) * sc;
                    p->mote[m].opa = mp * 0.85f;
                }
            }
        } else if (t < 0.76f) {
            const float u = (t - 0.52f) / 0.24f;
            const float aha = pulse_env(u, 0.0f, 1.0f, 0.20f);
            p->head_y = -20.0f * aha;
            for (int i = 0; i < 2; i++) {
                p->open_mul[i] = 1.0f + 0.24f * aha;
                p->pupil_scale[i] = 1.0f - 0.10f * aha;
                p->brow_y[i] = -24.0f * aha;
                p->brow_arch[i] = 0.95f * aha;
                p->brow_boost[i] = aha;
            }
            /* Bright eureka double-sparkle above the raised brow */
            p->sparkle[0].x = dir * 170.0f * sc;
            p->sparkle[0].y = -148.0f * sc;
            p->sparkle[0].radius = (6.0f + 10.0f * aha) * sc;
            p->sparkle[0].opa = aha;

            p->sparkle[1].x = dir * 214.0f * sc;
            p->sparkle[1].y = -114.0f * sc;
            p->sparkle[1].radius = (4.0f + 7.0f * aha) * sc;
            p->sparkle[1].opa = aha * 0.85f;
        } else {
            const float u = (t - 0.76f) / 0.24f;
            const float smile = pulse_env(u, 0.0f, 1.0f, 0.24f);
            p->head_y = -8.0f * smile;
            for (int i = 0; i < 2; i++) {
                p->arc[i] = (smile > 0.35f) ? 1.0f : 0.0f;
                p->open_mul[i] = 1.0f - 0.42f * smile;
                p->brow_y[i] = -12.0f * smile;
                p->brow_arch[i] = 0.70f * smile;
                p->brow_boost[i] = smile;
            }
        }
        break;
    }

    case SKIT_DOZE_JOLT: {
        /* 0..0.66 nodding off with rising vector Zzz -> 0.66..1.00 startled snap awake! */
        if (t < 0.66f) {
            const float u = t / 0.66f;
            const float droop = smoothstep01(u / 0.45f);
            const float sway = sinf(u * 2.5f * (float)M_PI) * 10.0f * droop;
            p->head_x = sway;
            p->head_y = 26.0f * droop;
            p->head_tilt = 8.0f * sinf(u * 2.0f * (float)M_PI) * droop;
            p->gaze_override = true;
            for (int i = 0; i < 2; i++) {
                p->open_mul[i] = 1.0f - 0.76f * droop;
                p->eye_dy[i] = 0.60f * droop;
                p->brow_y[i] = 12.0f * droop;
                p->brow_tilt[i] = -0.60f * droop;
                p->brow_arch[i] = -0.25f * droop;
                p->brow_boost[i] = 0.75f * droop;
            }
            /* Two staggered vector Z glyphs drifting up-right */
            for (int z = 0; z < IDLE_FACE_ZZZ_CNT; z++) {
                const float zu = u - (float)z * 0.24f;
                const float zp = pulse_env(zu, 0.08f, 0.74f, 0.16f);
                if (zp > 0.02f) {
                    const float prog = clampf((zu - 0.08f) / 0.66f, 0.0f, 1.0f);
                    p->zzz[z].x = (195.0f + 54.0f * prog + 10.0f * sinf(prog * 3.0f * (float)M_PI)) * sc;
                    p->zzz[z].y = (-42.0f - 108.0f * prog) * sc;
                    p->zzz[z].scale = (0.62f + 0.48f * prog) * (z == 0 ? 1.0f : 0.78f);
                    p->zzz[z].opa = zp;
                }
            }
        } else {
            const float u = (t - 0.66f) / 0.34f;
            const float jolt = pulse_env(u, 0.0f, 0.90f, 0.15f);
            const float look_lr = sinf(u * 2.5f * (float)M_PI) * jolt;
            p->head_y = -18.0f * pulse_env(u, 0.0f, 0.50f, 0.12f);
            p->head_x = 18.0f * look_lr;
            p->gaze_override = true;
            for (int i = 0; i < 2; i++) {
                p->open_mul[i] = 1.0f + 0.24f * jolt;
                p->pupil_scale[i] = 1.0f - 0.14f * jolt;
                p->eye_dx[i] = clampf(0.82f * look_lr, -1.0f, 1.0f);
                p->brow_y[i] = -24.0f * jolt;
                p->brow_arch[i] = 0.90f * jolt;
                p->brow_boost[i] = jolt;
            }
        }
        break;
    }

    default:
        break;
    }
}

/* ------------------------------------------------------------------------ */
/* Dirty-checked LVGL primitive writers                                      */
/* ------------------------------------------------------------------------ */

static void eye_size_apply(lv_obj_t *eye, eye_style_cache_t *cache, int32_t w, int32_t h)
{
    if (cache->valid && cache->eye_w == w && cache->eye_h == h) {
        return;
    }
    lv_obj_set_size(eye, w, h);
    cache->eye_w = w;
    cache->eye_h = h;
}

static int32_t quant4(int32_t v)
{
    return (v >= 0) ? (((v + 2) / 4) * 4) : (((v - 2) / 4) * 4);
}

static void load_config_if_dirty(void)
{
    if (!s_cfg_dirty) {
        return;
    }
    s_cfg_dirty = false;

    int32_t style = sys_config_get_i32_or(SYS_KEY_IDLE_STYLE, IDLE_STYLE_CLASSIC);
    int32_t theme = sys_config_get_i32_or(SYS_KEY_IDLE_THEME, IDLE_THEME_WHITE);
    int32_t info = sys_config_get_i32_or(SYS_KEY_IDLE_INFO, IDLE_INFO_CLOCK);
    bool touch = sys_config_get_bool_or(SYS_KEY_IDLE_TOUCH, true);
    int32_t mood = sys_config_get_i32_or(SYS_KEY_IDLE_MOOD, IDLE_MOOD_NORMAL);
    bool voice = sys_config_get_bool_or(SYS_KEY_IDLE_VOICE, true);
    bool hide_time = sys_config_get_bool_or(SYS_KEY_IDLE_HIDE_TIME, false);

    if (style < 0 || style >= IDLE_STYLE_MAX) style = IDLE_STYLE_CLASSIC;
    if (theme < 0 || theme >= IDLE_THEME_MAX) theme = IDLE_THEME_WHITE;
    if (info < 0 || info >= IDLE_INFO_MAX) info = IDLE_INFO_CLOCK;
    if (mood < 0 || mood >= IDLE_MOOD_MAX) mood = IDLE_MOOD_NORMAL;

    const bool visual_changed = (s_cfg.style != (idle_style_t)style) ||
                                (s_cfg.theme != (idle_theme_t)theme);
    const bool ambient_changed = (s_cfg.info_mode != (idle_info_mode_t)info) ||
                                 (s_cfg.hide_time != hide_time);

    s_cfg.style = (idle_style_t)style;
    s_cfg.theme = (idle_theme_t)theme;
    s_cfg.info_mode = (idle_info_mode_t)info;
    s_cfg.touch_interactive = touch;
    s_cfg.mood = (idle_mood_t)mood;
    s_cfg.voice_in_place = voice;
    s_cfg.hide_time = hide_time;

    if (visual_changed) {
        memset(s_style_cache, 0, sizeof(s_style_cache));
        memset(s_brow_cache, 0, sizeof(s_brow_cache));
        s_fg_valid = false;
    }
    if (ambient_changed) {
        idle_face_ambient_mark_dirty();
    }
}

const idle_face_cfg_t *idle_face_cfg(void)
{
    return &s_cfg;
}

void idle_face_reload_config(void)
{
    s_cfg_dirty = true;
}

static lv_color_t compute_fg_color(idle_face_state_t state)
{
    lv_color_t c = lv_color_hex(0xFFFFFF);
    switch (s_cfg.theme) {
    case IDLE_THEME_ICE:
        c = lv_color_hex(0x7AD7FF);
        break;
    case IDLE_THEME_AMBER:
        c = lv_color_hex(0xFFB35C);
        break;
    case IDLE_THEME_MINT:
        c = lv_color_hex(0x6EE7B7);
        break;
    case IDLE_THEME_SEMANTIC: {
        bool all_done = false;
        bool has_overdue = false;
        idle_face_ambient_todo_flags(&all_done, &has_overdue);
        if (state == IDLE_FACE_ERROR) {
            c = lv_color_hex(0xFF6B6B);
        } else if (state == IDLE_FACE_LISTENING || state == IDLE_FACE_THINKING ||
                   state == IDLE_FACE_SPEAKING || idle_face_voice_is_active()) {
            c = lv_color_hex(0x7AD7FF);
        } else if (idle_face_ambient_focus_active()) {
            c = idle_face_ambient_focus_break() ? lv_color_hex(0x6EE7B7)
                                                : lv_color_hex(0xB794F4);
        } else if (has_overdue) {
            c = lv_color_hex(0xFFB35C);
        } else if (all_done) {
            c = lv_color_hex(0x6EE7B7);
        } else {
            c = lv_color_hex(0xF2F4F8);
        }
        break;
    }
    case IDLE_THEME_WHITE:
    default:
        c = lv_color_hex(0xFFFFFF);
        break;
    }

    /* Night eye-care: softly dim and warm-shift toward #E8A860 in quiet hours. */
    if (ui_night_mode_is_quiet()) {
        if (s_cfg.theme == IDLE_THEME_WHITE || s_cfg.theme == IDLE_THEME_SEMANTIC) {
            c = lv_color_mix(lv_color_hex(0xE8A860), c, 175);
        }
        c = lv_color_mix(lv_color_black(), c, 64);
    }
    return c;
}

static void apply_fg_color(lv_color_t fg)
{
    if (s_fg_valid && lv_color_eq(s_fg_color, fg)) {
        return;
    }
    s_fg_color = fg;
    s_fg_valid = true;

    for (int i = 0; i < 2; i++) {
        if (s_face.eye[i] != NULL) {
            lv_obj_set_style_border_color(s_face.eye[i], fg, 0);
            lv_obj_set_style_bg_color(s_face.eye[i], fg, 0);
        }
        if (s_face.pupil[i] != NULL) {
            lv_obj_set_style_bg_color(s_face.pupil[i], fg, 0);
        }
        if (s_face.brow[i] != NULL) {
            lv_obj_set_style_line_color(s_face.brow[i], fg, 0);
        }
        for (int k = 0; k < 2; k++) {
            if (s_face.cross[i][k] != NULL) {
                lv_obj_set_style_line_color(s_face.cross[i][k], fg, 0);
            }
        }
    }
    for (int s = 0; s < IDLE_FACE_SPARKLE_CNT; s++) {
        for (int k = 0; k < 2; k++) {
            if (s_face.sparkle[s][k] != NULL) {
                lv_obj_set_style_line_color(s_face.sparkle[s][k], fg, 0);
            }
        }
    }
    for (int z = 0; z < IDLE_FACE_ZZZ_CNT; z++) {
        if (s_face.zzz[z] != NULL) {
            lv_obj_set_style_line_color(s_face.zzz[z], fg, 0);
        }
    }
    for (int m = 0; m < IDLE_FACE_MOTE_CNT; m++) {
        if (s_face.mote[m] != NULL) {
            lv_obj_set_style_bg_color(s_face.mote[m], fg, 0);
        }
    }
}

static void eye_outline_apply(lv_obj_t *eye, eye_style_cache_t *cache, lv_opa_t bg_opa,
                              int32_t border, lv_opa_t border_opa,
                              lv_border_side_t border_side, int32_t radius)
{
    if (cache->valid &&
        cache->bg_opa == bg_opa &&
        cache->border_width == border &&
        cache->border_opa == border_opa &&
        cache->border_side == border_side &&
        cache->radius == radius) {
        return;
    }

    lv_obj_set_style_bg_opa(eye, bg_opa, 0);
    lv_obj_set_style_border_width(eye, border, 0);
    lv_obj_set_style_border_opa(eye, border_opa, 0);
    lv_obj_set_style_border_side(eye, border_side, 0);
    lv_obj_set_style_radius(eye, radius, 0);

    cache->bg_opa = bg_opa;
    cache->border_width = border;
    cache->border_opa = border_opa;
    cache->border_side = border_side;
    cache->radius = radius;
}

static void lid_apply(lv_obj_t *lid, bool *cached_hidden, int32_t *cached_y,
                      int32_t *cached_rot, bool cache_valid,
                      bool show, int32_t y_ofs, int32_t rot_tenths)
{
    if (lid == NULL) {
        return;
    }
    const bool hide = !show;
    if (!cache_valid || *cached_hidden != hide) {
        if (hide) {
            lv_obj_add_flag(lid, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_remove_flag(lid, LV_OBJ_FLAG_HIDDEN);
        }
        *cached_hidden = hide;
    }
    if (hide) {
        return;
    }
    if (!cache_valid || *cached_y != y_ofs) {
        lv_obj_align(lid, LV_ALIGN_CENTER, 0, y_ofs);
        *cached_y = y_ofs;
    }
    if (!cache_valid || *cached_rot != rot_tenths) {
        lv_obj_set_style_transform_rotation(lid, rot_tenths, 0);
        *cached_rot = rot_tenths;
    }
}

static void pupil_style_apply(lv_obj_t *pupil, eye_style_cache_t *cache,
                              int32_t pw, int32_t ph, int32_t radius, lv_opa_t bg_opa)
{
    const bool hide = (bg_opa <= 2 || pw <= 2 || ph <= 2);
    if (!cache->valid || cache->pupil_hidden != hide) {
        if (hide) {
            lv_obj_add_flag(pupil, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_remove_flag(pupil, LV_OBJ_FLAG_HIDDEN);
        }
        cache->pupil_hidden = hide;
    }
    if (hide) {
        return;
    }

    if (!cache->valid || cache->pupil_w != pw || cache->pupil_h != ph) {
        lv_obj_set_size(pupil, pw, ph);
        cache->pupil_w = pw;
        cache->pupil_h = ph;
    }
    if (!cache->valid || cache->pupil_radius != radius) {
        lv_obj_set_style_radius(pupil, radius, 0);
        cache->pupil_radius = radius;
    }
    if (!cache->valid || cache->pupil_bg_opa != bg_opa) {
        lv_obj_set_style_bg_opa(pupil, bg_opa, 0);
        cache->pupil_bg_opa = bg_opa;
    }
}

static void cross_line_apply(lv_obj_t *line, eye_style_cache_t *cache, int k, bool show,
                             int32_t width, int32_t ax, int32_t ay)
{
    const bool hide = !show;
    if (!cache->valid || cache->cross_hidden[k] != hide) {
        if (hide) {
            lv_obj_add_flag(line, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_remove_flag(line, LV_OBJ_FLAG_HIDDEN);
        }
        cache->cross_hidden[k] = hide;
    }
    if (hide) {
        return;
    }

    if (!cache->valid || cache->line_opa[k] != LV_OPA_COVER) {
        lv_obj_set_style_line_opa(line, LV_OPA_COVER, 0);
        cache->line_opa[k] = LV_OPA_COVER;
    }
    if (!cache->valid || cache->line_width[k] != width) {
        lv_obj_set_style_line_width(line, width, 0);
        cache->line_width[k] = width;
    }
    if (!cache->valid || cache->line_ax[k] != ax || cache->line_ay[k] != ay) {
        cache->line_ax[k] = ax;
        cache->line_ay[k] = ay;
        lv_obj_align(line, LV_ALIGN_CENTER, ax, ay);
    }
}

static void brow_apply(int i, lv_opa_t opa, int32_t ax, int32_t ay, float tilt, float arch,
                       int32_t line_w)
{
    lv_obj_t *brow = s_face.brow[i];
    if (brow == NULL) {
        return;
    }
    brow_cache_t *c = &s_brow_cache[i];
    const bool hide = (opa <= 4);

    if (!c->valid || c->hidden != hide) {
        if (hide) {
            lv_obj_add_flag(brow, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_remove_flag(brow, LV_OBJ_FLAG_HIDDEN);
        }
        c->hidden = hide;
    }
    if (hide) {
        c->valid = true;
        return;
    }

    const int32_t box_w = IDLE_FACE_BROW_BOX_W;
    const int32_t box_h = IDLE_FACE_BROW_BOX_H;
    const float mid_y = (float)box_h * 0.5f;
    const float margin = 8.0f;

    const float y_inner = clampf(mid_y + tilt * 14.0f, margin, (float)box_h - margin);
    const float y_outer = clampf(mid_y - tilt * 14.0f, margin, (float)box_h - margin);
    const float y0 = (i == 0) ? y_outer : y_inner;
    const float y2 = (i == 0) ? y_inner : y_outer;
    const float y_ctrl = clampf(0.5f * (y0 + y2) - arch * 24.0f, 2.0f, (float)box_h - 2.0f);

    /* 5-point quadratic Bezier for silky curved eyebrows (no sharp chevron). */
    static const float k_u[5] = { 0.00f, 0.25f, 0.50f, 0.75f, 1.00f };
    const float x0 = 12.0f;
    const float x_span = (float)(box_w - 24);
    bool pts_changed = !c->valid;
    for (int k = 0; k < 5; k++) {
        const float u = k_u[k];
        const float omt = 1.0f - u;
        const float yf = omt * omt * y0 + 2.0f * omt * u * y_ctrl + u * u * y2;
        const int32_t yi = (int32_t)clampf(yf, margin, (float)box_h - margin);
        if (c->py[k] != yi || !c->valid) {
            pts_changed = true;
            c->py[k] = yi;
            s_brow_points[i][k] = (lv_point_precise_t){
                .x = (lv_value_precise_t)(int32_t)(x0 + x_span * u),
                .y = (lv_value_precise_t)yi,
            };
        }
    }
    if (pts_changed) {
        lv_line_set_points(brow, s_brow_points[i], 5);
    }
    if (!c->valid || c->opa != opa) {
        lv_obj_set_style_line_opa(brow, opa, 0);
        c->opa = opa;
    }
    if (!c->valid || c->width != line_w) {
        lv_obj_set_style_line_width(brow, line_w, 0);
        c->width = line_w;
    }
    if (!c->valid || c->ax != ax || c->ay != ay) {
        c->ax = ax;
        c->ay = ay;
        lv_obj_align(brow, LV_ALIGN_CENTER, ax, ay);
    }
    c->valid = true;
}

static void sparkle_apply(int s, const prop_sparkle_t *sp)
{
    lv_obj_t *h_line = s_face.sparkle[s][0];
    lv_obj_t *v_line = s_face.sparkle[s][1];
    if (h_line == NULL || v_line == NULL) {
        return;
    }

    sparkle_cache_t *c = &s_sparkle_cache[s];
    const lv_opa_t opa = (lv_opa_t)(clampf(sp->opa, 0.0f, 1.0f) * (float)LV_OPA_COVER);
    const int32_t r = (int32_t)clampf(sp->radius, 0.0f, (float)(IDLE_FACE_SPARKLE_BOX / 2 - 2));
    const bool hide = (opa <= 4 || r < 3);

    if (!c->valid || c->hidden != hide) {
        if (hide) {
            lv_obj_add_flag(h_line, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(v_line, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_remove_flag(h_line, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(v_line, LV_OBJ_FLAG_HIDDEN);
        }
        c->hidden = hide;
    }
    if (hide) {
        c->valid = true;
        return;
    }

    const int32_t mid = IDLE_FACE_SPARKLE_BOX / 2;
    if (!c->valid || c->radius != r) {
        /* Slightly taller vertical ray reads as a magical star glint, not a '+'. */
        const int32_t rx = (int32_t)((float)r * 0.85f);
        const int32_t ry = (r + 2 < mid - 2) ? (r + 2) : (mid - 2);
        s_sparkle_points[s][0][0] = (lv_point_precise_t){ .x = (lv_value_precise_t)(mid - rx),
                                                          .y = (lv_value_precise_t)mid };
        s_sparkle_points[s][0][1] = (lv_point_precise_t){ .x = (lv_value_precise_t)(mid + rx),
                                                          .y = (lv_value_precise_t)mid };
        s_sparkle_points[s][1][0] = (lv_point_precise_t){ .x = (lv_value_precise_t)mid,
                                                          .y = (lv_value_precise_t)(mid - ry) };
        s_sparkle_points[s][1][1] = (lv_point_precise_t){ .x = (lv_value_precise_t)mid,
                                                          .y = (lv_value_precise_t)(mid + ry) };
        lv_line_set_points(h_line, s_sparkle_points[s][0], 2);
        lv_line_set_points(v_line, s_sparkle_points[s][1], 2);
        c->radius = r;
    }
    if (!c->valid || c->opa != opa) {
        lv_obj_set_style_line_opa(h_line, opa, 0);
        lv_obj_set_style_line_opa(v_line, opa, 0);
        c->opa = opa;
    }
    const int32_t ax = (int32_t)sp->x;
    const int32_t ay = (int32_t)sp->y;
    if (!c->valid || c->ax != ax || c->ay != ay) {
        c->ax = ax;
        c->ay = ay;
        lv_obj_align(h_line, LV_ALIGN_CENTER, ax, ay);
        lv_obj_align(v_line, LV_ALIGN_CENTER, ax, ay);
    }
    c->valid = true;
}

static void zzz_apply(int z, const prop_zzz_t *zp)
{
    lv_obj_t *line = s_face.zzz[z];
    if (line == NULL) {
        return;
    }

    zzz_cache_t *c = &s_zzz_cache[z];
    const lv_opa_t opa = (lv_opa_t)(clampf(zp->opa, 0.0f, 1.0f) * (float)LV_OPA_COVER);
    const float sc = clampf(zp->scale, 0.0f, 1.3f);
    const int32_t hw = (int32_t)clampf(12.0f * sc, 0.0f, (float)(IDLE_FACE_ZZZ_BOX_W / 2 - 3));
    const int32_t hh = (int32_t)clampf(14.0f * sc, 0.0f, (float)(IDLE_FACE_ZZZ_BOX_H / 2 - 3));
    const bool hide = (opa <= 4 || hw < 4 || hh < 4);

    if (!c->valid || c->hidden != hide) {
        if (hide) {
            lv_obj_add_flag(line, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_remove_flag(line, LV_OBJ_FLAG_HIDDEN);
        }
        c->hidden = hide;
    }
    if (hide) {
        c->valid = true;
        return;
    }

    if (!c->valid || c->hw != hw || c->hh != hh) {
        const int32_t cx = IDLE_FACE_ZZZ_BOX_W / 2;
        const int32_t cy = IDLE_FACE_ZZZ_BOX_H / 2;
        s_zzz_points[z][0] = (lv_point_precise_t){ .x = (lv_value_precise_t)(cx - hw),
                                                   .y = (lv_value_precise_t)(cy - hh) };
        s_zzz_points[z][1] = (lv_point_precise_t){ .x = (lv_value_precise_t)(cx + hw),
                                                   .y = (lv_value_precise_t)(cy - hh) };
        s_zzz_points[z][2] = (lv_point_precise_t){ .x = (lv_value_precise_t)(cx - hw),
                                                   .y = (lv_value_precise_t)(cy + hh) };
        s_zzz_points[z][3] = (lv_point_precise_t){ .x = (lv_value_precise_t)(cx + hw),
                                                   .y = (lv_value_precise_t)(cy + hh) };
        lv_line_set_points(line, s_zzz_points[z], 4);
        c->hw = hw;
        c->hh = hh;
    }
    if (!c->valid || c->opa != opa) {
        lv_obj_set_style_line_opa(line, opa, 0);
        c->opa = opa;
    }
    const int32_t ax = (int32_t)zp->x;
    const int32_t ay = (int32_t)zp->y;
    if (!c->valid || c->ax != ax || c->ay != ay) {
        c->ax = ax;
        c->ay = ay;
        lv_obj_align(line, LV_ALIGN_CENTER, ax, ay);
    }
    c->valid = true;
}

static void mote_apply(int m, const prop_mote_t *mp)
{
    lv_obj_t *dot = s_face.mote[m];
    if (dot == NULL) {
        return;
    }

    mote_cache_t *c = &s_mote_cache[m];
    const lv_opa_t opa = (lv_opa_t)(clampf(mp->opa, 0.0f, 1.0f) * (float)LV_OPA_COVER);
    const int32_t sz = (int32_t)clampf(mp->size, 0.0f, 24.0f);
    const bool hide = (opa <= 4 || sz < 3);

    if (!c->valid || c->hidden != hide) {
        if (hide) {
            lv_obj_add_flag(dot, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_remove_flag(dot, LV_OBJ_FLAG_HIDDEN);
        }
        c->hidden = hide;
    }
    if (hide) {
        c->valid = true;
        return;
    }

    if (!c->valid || c->size != sz) {
        lv_obj_set_size(dot, sz, sz);
        c->size = sz;
    }
    if (!c->valid || c->opa != opa) {
        lv_obj_set_style_bg_opa(dot, opa, 0);
        c->opa = opa;
    }
    const int32_t ax = (int32_t)mp->x;
    const int32_t ay = (int32_t)mp->y;
    if (!c->valid || c->ax != ax || c->ay != ay) {
        c->ax = ax;
        c->ay = ay;
        lv_obj_align(dot, LV_ALIGN_CENTER, ax, ay);
    }
    c->valid = true;
}

/* ------------------------------------------------------------------------ */
/* Main renderer                                                             */
/* ------------------------------------------------------------------------ */

static void apply_params(uint32_t now)
{
    if (!s_attached) {
        return;
    }

    const idle_face_state_t state = effective_state();
    const float sc = ui_scale();
    const float slow_s = (float)now * 0.001f;

    /* Evaluate playful mini-skit when neutral (never fights explicit expressions). */
    skit_pose_t pose;
    if (state == IDLE_FACE_NORMAL && !s_override_active && s_state == IDLE_FACE_NORMAL) {
        eval_active_skit(now, &pose);
    } else {
        skit_pose_init(&pose);
    }

    /* Touch interaction overrides (look-at-finger, head-pat, poke squint). */
    bool touch_gaze_override = false;
    float touch_dx[2] = { 0.0f, 0.0f };
    float touch_dy[2] = { 0.0f, 0.0f };
    float touch_hx = 0.0f;
    float touch_hy = 0.0f;
    float touch_open_l = 1.0f;
    float touch_open_r = 1.0f;
    bool touch_happy_pat = false;
    idle_face_touch_get_gaze(&touch_gaze_override, touch_dx, touch_dy);
    idle_face_touch_get_nudge(&touch_hx, &touch_hy, &touch_open_l, &touch_open_r, &touch_happy_pat);
    if (touch_happy_pat) {
        pose.arc[0] = 1.0f;
        pose.arc[1] = 1.0f;
        pose.brow_y[0] = -12.0f;
        pose.brow_y[1] = -12.0f;
        pose.brow_arch[0] = 0.85f;
        pose.brow_arch[1] = 0.85f;
        pose.brow_boost[0] = 1.0f;
        pose.brow_boost[1] = 1.0f;
        const float tw = 0.55f + 0.45f * sinf(slow_s * 8.0f);
        pose.sparkle[0] = (prop_sparkle_t){ -225.0f * sc, -66.0f * sc, (6.0f + 6.0f * tw) * sc, tw };
        pose.sparkle[1] = (prop_sparkle_t){ 225.0f * sc, -66.0f * sc, (6.0f + 6.0f * tw) * sc, tw };
    }
    pose.open_mul[0] *= touch_open_l;
    pose.open_mul[1] *= touch_open_r;
    pose.head_x += touch_hx;
    pose.head_y += touch_hy;

    /* Voice RMS audio level (0..1) from voice_service via idle_face_voice. */
    const float audio_lvl = idle_face_voice_smoothed_level();

    /* Speaking cadence (real audio RMS when available, else two-harmonic cadence). */
    float talk_open = 0.0f;
    float talk_dy = 0.0f;
    if (state == IDLE_FACE_SPEAKING) {
        const float raw = (audio_lvl > 0.02f)
                              ? audio_lvl
                              : (0.5f + 0.34f * sinf(s_phase * 2.0f * (float)M_PI) +
                                 0.18f * sinf(s_phase * 4.0f * (float)M_PI + 0.7f));
        talk_open = 0.28f * raw;
        talk_dy = -9.0f * raw;
    }

    /* Breathing: organic eye height + chest-coupled vertical lift. */
    const float breath_phase = (s_breath_period_ms == 0)
                                   ? 0.0f
                                   : (float)s_breath_ms / (float)s_breath_period_ms;
    const float breath_sin = sinf(breath_phase * 2.0f * (float)M_PI);
    const float breath = 1.0f + (IDLE_FACE_BREATH_AMP * motion_env(now)) * breath_sin;
    float wake_add = wake_env(now);
    if (s_wake_confirm_active) {
        const uint32_t w_el = now - s_wake_confirm_from_ms;
        if (w_el < 120u) {
            const float wt = (float)w_el / 120.0f;
            wake_add += 0.26f * sinf(wt * (float)M_PI);
        }
    }
    float base_open = (s_current.open + talk_open) * breath * motion_env(now) + wake_add;
    if (state == IDLE_FACE_LISTENING && audio_lvl > 0.01f) {
        base_open += 0.14f * audio_lvl;
    }

    const float eff_drowsy = clampf(s_drowsy + idle_face_ambient_drowsy_bias(), 0.0f, 1.0f);
    base_open *= 1.0f - (IDLE_FACE_DROWSY_OPEN * eff_drowsy);

    const float perk = perk_env(now);
    base_open += perk;
    base_open += settle_env(now);

    if (state == IDLE_FACE_BLINK && s_blink_depth < 0.999f) {
        base_open = 1.0f - (1.0f - base_open) * s_blink_depth;
    }

    const float nod = nod_env(now);
    if (nod > 0.0f) {
        base_open *= 1.0f - nod;
    }
    base_open = clampf(base_open, 0.04f, 1.6f);

    /* Explicit-state embellishments (brows, sparkles, Zzz, thought dots). */
    float state_brow_y[2] = { 0.0f, 0.0f };
    float state_brow_tilt[2] = { 0.0f, 0.0f };
    float state_brow_arch[2] = { 0.20f, 0.20f };
    float state_brow_opa[2] = { 145.0f, 145.0f };
    float state_head_y = talk_dy;

    if (state == IDLE_FACE_HAPPY) {
        const float mood_amp = (s_cfg.mood == IDLE_MOOD_CALM) ? 0.55f : 1.0f;
        const float hb = fabsf(sinf(slow_s * 5.2f)) * mood_amp;
        state_head_y -= 6.0f * hb;
        for (int i = 0; i < 2; i++) {
            state_brow_y[i] = -14.0f - 4.0f * hb;
            state_brow_arch[i] = 0.85f;
            state_brow_opa[i] = (float)LV_OPA_COVER;
        }
        /* Gentle joyful corner sparkles */
        const float tw0 = 0.55f + 0.45f * sinf(slow_s * 7.5f);
        const float tw1 = 0.55f + 0.45f * sinf(slow_s * 7.5f + 2.2f);
        pose.sparkle[0] = (prop_sparkle_t){ -230.0f * sc, -66.0f * sc, (6.0f + 7.0f * tw0) * sc, tw0 };
        pose.sparkle[1] = (prop_sparkle_t){ 230.0f * sc, -66.0f * sc, (6.0f + 7.0f * tw1) * sc, tw1 };
    } else if (state == IDLE_FACE_ERROR) {
        for (int i = 0; i < 2; i++) {
            state_brow_y[i] = 10.0f;
            state_brow_tilt[i] = 0.90f;
            state_brow_arch[i] = -0.25f;
            state_brow_opa[i] = (float)LV_OPA_COVER;
        }
    } else if (state == IDLE_FACE_SLEEPY) {
        for (int i = 0; i < 2; i++) {
            state_brow_y[i] = 10.0f;
            state_brow_tilt[i] = -0.60f;
            state_brow_arch[i] = -0.20f;
            state_brow_opa[i] = 200.0f;
        }
        /* Gentle floating Zzz loop */
        for (int z = 0; z < IDLE_FACE_ZZZ_CNT; z++) {
            const float cyc = fmodf(slow_s * 0.34f + (float)z * 0.50f, 1.0f);
            const float zp = pulse_env(cyc, 0.0f, 1.0f, 0.22f);
            pose.zzz[z] = (prop_zzz_t){
                .x = (195.0f + 56.0f * cyc + 8.0f * sinf(cyc * 4.0f * (float)M_PI)) * sc,
                .y = (-36.0f - 104.0f * cyc) * sc,
                .scale = (0.60f + 0.48f * cyc) * (z == 0 ? 1.0f : 0.78f),
                .opa = zp,
            };
        }
    } else if (state == IDLE_FACE_THINKING) {
        state_brow_y[0] = -14.0f;
        state_brow_arch[0] = 0.65f;
        state_brow_y[1] = 6.0f;
        state_brow_tilt[1] = 0.40f;
        state_brow_opa[0] = (float)LV_OPA_COVER;
        state_brow_opa[1] = (float)LV_OPA_COVER;
        for (int m = 0; m < 3; m++) {
            const float bob = sinf(slow_s * 3.6f - (float)m * 0.9f);
            pose.mote[m] = (prop_mote_t){
                .x = (176.0f + (float)m * 22.0f) * sc,
                .y = (-104.0f - (float)m * 18.0f + 5.0f * bob) * sc,
                .size = (6.0f + (float)m * 2.5f) * sc,
                .opa = 0.65f + 0.30f * (0.5f + 0.5f * bob),
            };
        }
    } else if (state == IDLE_FACE_LISTENING) {
        const float att = (audio_lvl > 0.02f) ? audio_lvl : (0.5f + 0.5f * sinf(slow_s * 4.2f));
        for (int i = 0; i < 2; i++) {
            state_brow_y[i] = -16.0f - 6.0f * att;
            state_brow_arch[i] = 0.75f + 0.15f * att;
            state_brow_opa[i] = (float)LV_OPA_COVER;
        }
    } else if (state == IDLE_FACE_SPEAKING) {
        const float spk_boost = (audio_lvl > 0.02f) ? audio_lvl : (talk_open / 0.28f);
        for (int i = 0; i < 2; i++) {
            state_brow_y[i] = -10.0f + talk_dy * 0.8f;
            state_brow_arch[i] = 0.55f + 0.35f * spk_boost;
            state_brow_opa[i] = 225.0f;
        }
    } else if (state == IDLE_FACE_SYNCING) {
        for (int i = 0; i < 2; i++) {
            const float w = sinf((s_phase * 2.0f + (float)i * 0.5f) * (float)M_PI);
            state_brow_y[i] = -8.0f + 6.0f * w;
            state_brow_arch[i] = 0.40f + 0.25f * w;
            state_brow_opa[i] = 210.0f;
        }
    } else {
        /* Neutral/Blink: gentle living brows that respond to perk, drowsiness & blinks */
        const float perk_norm = (IDLE_FACE_PERK_OPEN > 0.0f) ? (perk / IDLE_FACE_PERK_OPEN) : 0.0f;
        for (int i = 0; i < 2; i++) {
            state_brow_y[i] = -16.0f * perk_norm + 8.0f * s_drowsy + 6.0f * nod +
                              (state == IDLE_FACE_BLINK ? 8.0f : 0.0f);
            state_brow_tilt[i] = -0.35f * s_drowsy - 0.30f * nod;
            state_brow_arch[i] = 0.22f + 0.55f * perk_norm - 0.25f * s_drowsy;
            state_brow_opa[i] = 145.0f + 110.0f * clampf(perk_norm + pose.brow_boost[i], 0.0f, 1.0f);
        }
        /* Show subtle Zzz during deep drowsy nods too! */
        if (nod > 0.25f && s_skit == SKIT_NONE) {
            pose.zzz[0] = (prop_zzz_t){
                .x = (205.0f + 18.0f * nod) * sc,
                .y = (-52.0f - 36.0f * nod) * sc,
                .scale = 0.72f + 0.22f * nod,
                .opa = (nod - 0.25f) * 1.1f,
            };
        }
    }

    /* Smooth head & brow targets so preempting any skit never snaps. */
    const bool neutral_face = (state == IDLE_FACE_NORMAL && !s_override_active && s_state == IDLE_FACE_NORMAL);
    const float mood_drift = (s_cfg.mood == IDLE_MOOD_CALM) ? 0.55f : 1.0f;
    const float drift_gate = (neutral_face ? 1.0f : 0.0f) * mood_drift;
    const float drift_x = IDLE_FACE_DRIFT_X_PX * drift_gate *
                          (0.6f * sinf(slow_s * 0.37f) + 0.4f * sinf(slow_s * 0.21f));
    const float drift_y = IDLE_FACE_DRIFT_Y_PX * drift_gate *
                          (0.6f * sinf(slow_s * 0.29f) + 0.4f * sinf(slow_s * 0.16f));

    const float look_head_x = (s_skit == SKIT_NONE) ? (s_look_dx * IDLE_FACE_LOOK_HEAD_X_PX) : 0.0f;
    const float look_head_y = (s_skit == SKIT_NONE) ? (s_look_dy * IDLE_FACE_LOOK_HEAD_Y_PX) : 0.0f;

    const float target_head_x = (drift_x + look_head_x + pose.head_x) * sc;
    const float target_head_y = (drift_y + look_head_y + pose.head_y + state_head_y) * sc;
    const float target_tilt = (pose.head_tilt + ((s_skit == SKIT_NONE) ? s_look_dx * 4.5f : 0.0f)) * sc;
    const float target_gap = pose.gap_delta * sc;

    s_head_x = xfade_value(s_head_x, target_head_x, IDLE_FACE_HEAD_GAIN, 0.05f);
    s_head_y = xfade_value(s_head_y, target_head_y, IDLE_FACE_HEAD_GAIN, 0.05f);
    s_head_tilt = xfade_value(s_head_tilt, target_tilt, 0.16f, 0.05f);
    s_gap_delta = xfade_value(s_gap_delta, target_gap, 0.18f, 0.05f);

    for (int i = 0; i < 2; i++) {
        const float by_want = (state_brow_y[i] + pose.brow_y[i]) * sc;
        const float bt_want = clampf(state_brow_tilt[i] + pose.brow_tilt[i], -1.0f, 1.0f);
        const float ba_want = clampf(state_brow_arch[i] + pose.brow_arch[i], -1.0f, 1.0f);
        const float bo_want = clampf(state_brow_opa[i], 0.0f, (float)LV_OPA_COVER);

        s_brow_y_cur[i] = xfade_value(s_brow_y_cur[i], by_want, 0.24f, 0.05f);
        s_brow_tilt_cur[i] = xfade_value(s_brow_tilt_cur[i], bt_want, 0.24f, 0.005f);
        s_brow_arch_cur[i] = xfade_value(s_brow_arch_cur[i], ba_want, 0.24f, 0.005f);
        s_brow_opa_cur[i] = xfade_value(s_brow_opa_cur[i], bo_want, 0.22f, 0.5f);
    }

    const float breath_lift = IDLE_FACE_BREATH_EYE_DY * sc * breath_sin * motion_env(now);
    const float shake_x = shake_env(now) * sc;
    const int32_t ambient_y = idle_face_ambient_y_offset();

    const int32_t face_x = (int32_t)(s_head_x + shake_x);
    const int32_t face_y = (int32_t)(s_current.eye_dy * sc +
                                     (IDLE_FACE_DROWSY_EYE_DY * sc * eff_drowsy) +
                                     s_head_y + breath_lift) + ambient_y;

    /* Apply theme / semantic / night-mode foreground color. */
    const lv_color_t fg_color = compute_fg_color(state);
    apply_fg_color(fg_color);

    /* Fake 3-D perspective foreshortening when turning the head horizontally. */
    const float turn = clampf(s_head_x / (54.0f * sc), -1.0f, 1.0f);
    const float persp_gap = -8.0f * sc * fabsf(turn);
    const int32_t dyn_gap = (int32_t)((float)s_eye_gap + s_gap_delta + persp_gap);

    const int32_t base_border = (int32_t)((float)CONFIG_TODOHELPER_IDLE_LINE_WIDTH *
                                          s_current.width_scale);
    const int32_t border = (s_cfg.style == IDLE_STYLE_PIXEL) ? (base_border + 2) : base_border;
    const int32_t brow_lw = (CONFIG_TODOHELPER_IDLE_LINE_WIDTH > 2)
                                ? (CONFIG_TODOHELPER_IDLE_LINE_WIDTH - 2)
                                : CONFIG_TODOHELPER_IDLE_LINE_WIDTH;
    const bool cross_mode = s_current.cross > 0.5f;
    const bool capsule_mode = (s_cfg.style == IDLE_STYLE_CAPSULE);
    const bool pixel_mode = (s_cfg.style == IDLE_STYLE_PIXEL);
    const bool cat_mode = (s_cfg.style == IDLE_STYLE_CAT);

    for (int i = 0; i < 2; i++) {
        lv_obj_t *eye = s_face.eye[i];
        lv_obj_t *pupil = s_face.pupil[i];
        eye_style_cache_t *cache = &s_style_cache[i];
        if (eye == NULL) {
            continue;
        }

        const float lid = (state == IDLE_FACE_BLINK) ? s_eye_lid[i] : 1.0f;
        float open_i = clampf(1.0f - (1.0f - base_open) * lid, 0.04f, 1.6f);
        open_i = clampf(open_i * pose.open_mul[i] + pose.open_add[i], 0.04f, 1.6f);

        const float arc_val = (pose.arc[i] > s_current.arc) ? pose.arc[i] : s_current.arc;
        const bool arc_mode = !cross_mode && (arc_val > 0.5f);

        /* Volume-preserving squash-and-stretch + 3-D turn foreshortening. */
        const float squash = (open_i < 1.0f)
                                 ? (1.0f + 0.13f * (1.0f - open_i))
                                 : (1.0f - 0.07f * clampf(open_i - 1.0f, 0.0f, 0.5f));
        const float persp_w = (i == 0) ? (1.0f + 0.06f * turn) : (1.0f - 0.06f * turn);
        const float persp_h = (i == 0) ? (1.0f + 0.04f * turn) : (1.0f - 0.04f * turn);

        int32_t eye_w = (int32_t)((float)s_eye_base_w *
                                  (1.0f + 0.05f * arc_val) *
                                  squash * persp_w * pose.width_mul[i]);
        int32_t eye_h = (int32_t)((float)s_eye_base_h * open_i * persp_h);
        int32_t render_h = (arc_mode && !capsule_mode)
                               ? (eye_h / 2 > 8 ? eye_h / 2 : 8)
                               : (eye_h > 8 ? eye_h : 8);

        const int32_t eye_x = (i == 0) ? -(int32_t)(dyn_gap / 2 + (int32_t)s_eye_base_w / 2)
                                       : (int32_t)(dyn_gap / 2 + (int32_t)s_eye_base_w / 2);
        const int32_t tilt_dy = (i == 0) ? -(int32_t)s_head_tilt : (int32_t)s_head_tilt;

        int32_t eye_ax = eye_x + face_x;
        int32_t eye_ay = face_y + tilt_dy;
        if (pixel_mode) {
            eye_w = quant4(eye_w);
            render_h = quant4(render_h);
            eye_ax = quant4(eye_ax);
            eye_ay = quant4(eye_ay);
        }

        eye_size_apply(eye, cache, eye_w, render_h);
        if (!cache->valid || cache->eye_ax != eye_ax || cache->eye_ay != eye_ay) {
            cache->eye_ax = eye_ax;
            cache->eye_ay = eye_ay;
            lv_obj_align(eye, LV_ALIGN_CENTER, eye_ax, eye_ay);
        }

        int32_t eye_radius = LV_RADIUS_CIRCLE;
        if (pixel_mode) {
            eye_radius = 0;
        } else if (capsule_mode) {
            const int32_t min_wh = (eye_w < render_h) ? eye_w : render_h;
            const int32_t cap_r = (int32_t)(34.0f * sc);
            eye_radius = (cap_r < min_wh / 2) ? cap_r : (min_wh / 2);
        }

        if (capsule_mode) {
            eye_outline_apply(eye, cache, cross_mode ? LV_OPA_TRANSP : LV_OPA_COVER,
                              0, LV_OPA_TRANSP, LV_BORDER_SIDE_FULL, eye_radius);
        } else {
            eye_outline_apply(eye, cache, LV_OPA_TRANSP, border,
                              cross_mode ? LV_OPA_TRANSP : LV_OPA_COVER,
                              arc_mode ? LV_BORDER_SIDE_TOP : LV_BORDER_SIDE_FULL,
                              eye_radius);
        }

        /* Capsule-mode rotating black eyelid masks for expressive silhouettes. */
        bool show_top_lid = false;
        int32_t top_lid_y = -render_h;
        int32_t top_lid_rot = 0;
        bool show_bot_lid = false;
        int32_t bot_lid_y = render_h;
        int32_t bot_lid_rot = 0;
        if (capsule_mode && !cross_mode) {
            if (arc_mode) {
                /* Carve happy crescent from bottom. */
                show_bot_lid = true;
                bot_lid_y = (int32_t)((float)render_h * 0.42f);
                bot_lid_rot = (i == 0) ? -50 : 50;
            } else if (state == IDLE_FACE_ERROR || s_brow_tilt_cur[i] > 0.35f) {
                show_top_lid = true;
                top_lid_y = -(int32_t)((float)render_h * 0.56f);
                top_lid_rot = (i == 0) ? 180 : -180;
            } else if (state == IDLE_FACE_SLEEPY || eff_drowsy > 0.30f || s_brow_tilt_cur[i] < -0.25f) {
                show_top_lid = true;
                const float droop = (state == IDLE_FACE_SLEEPY) ? 0.50f : (0.30f + 0.25f * eff_drowsy);
                top_lid_y = -(int32_t)((float)render_h * (0.95f - droop));
                top_lid_rot = (i == 0) ? -140 : 140;
            }
        }
        lid_apply(s_face.lid_top[i], &cache->lid_top_hidden, &cache->lid_top_y,
                  &cache->lid_top_rot, cache->valid, show_top_lid, top_lid_y, top_lid_rot);
        lid_apply(s_face.lid_bot[i], &cache->lid_bot_hidden, &cache->lid_bot_y,
                  &cache->lid_bot_rot, cache->valid, show_bot_lid, bot_lid_y, bot_lid_rot);

        /* Eyebrow floating cleanly above the eye outline */
        const int32_t brow_rest_gap = (int32_t)(24.0f * sc);
        const int32_t brow_ax = eye_ax;
        const int32_t brow_ay = eye_ay - (render_h / 2) - brow_rest_gap + (int32_t)s_brow_y_cur[i];
        brow_apply(i, (lv_opa_t)s_brow_opa_cur[i], brow_ax, brow_ay,
                   s_brow_tilt_cur[i], s_brow_arch_cur[i], brow_lw);

        /* Pupil */
        if (pupil != NULL) {
            float scale = s_pupil_scale * pose.pupil_scale[i];
            if (state == IDLE_FACE_LISTENING) {
                scale *= 1.08f + 0.14f * audio_lvl;
            }
            if (perk > 0.0f) {
                scale *= 1.0f + (perk / IDLE_FACE_PERK_OPEN) * IDLE_FACE_PERK_PUPIL;
            }
            const int32_t min_dim = (eye_w < eye_h) ? eye_w : eye_h;
            int32_t pupil_w = (int32_t)((float)min_dim * 0.35f * clampf(scale, 0.5f, 1.5f));
            int32_t pupil_h = pupil_w;
            int32_t pupil_radius = pixel_mode ? 0 : LV_RADIUS_CIRCLE;
            if (cat_mode) {
                const float slit_frac = clampf(
                    0.26f + 0.39f * ((scale - 0.85f) / 0.45f) +
                        (ui_night_mode_is_quiet() ? 0.14f : 0.0f) -
                        (idle_face_ambient_focus_active() ? 0.10f : 0.0f),
                    0.26f, 0.65f);
                pupil_h = (int32_t)((float)eye_h * 0.54f * clampf(scale, 0.6f, 1.3f));
                pupil_w = (int32_t)((float)eye_w * 0.48f * slit_frac);
                if (pupil_w < 8) pupil_w = 8;
                if (pupil_h < pupil_w + 4) pupil_h = pupil_w + 4;
                pupil_radius = LV_RADIUS_CIRCLE;
            } else if (pixel_mode) {
                pupil_w = quant4(pupil_w);
                pupil_h = pupil_w;
            }

            const int32_t travel_x = (eye_w - pupil_w) / 2 - border;
            const int32_t travel_y = (eye_h - pupil_h) / 2 - border;

            const float pupil_fade = sqrtf(clampf(open_i, 0.0f, 1.0f));
            float opacity = s_current.pupil;
            if (arc_mode || cross_mode || capsule_mode) {
                opacity = 0.0f;
            }
            opacity *= pupil_fade;
            opacity = clampf(opacity, 0.0f, 1.0f);
            pupil_style_apply(pupil, cache, pupil_w, pupil_h, pupil_radius,
                              (lv_opa_t)(opacity * (float)LV_OPA_COVER));

            if (!cache->pupil_hidden) {
                float dx, dy;
                if (touch_gaze_override) {
                    dx = touch_dx[i];
                    dy = touch_dy[i];
                } else if (state == IDLE_FACE_SYNCING) {
                    dx = 0.78f * cosf(s_phase * 2.0f * (float)M_PI);
                    dy = 0.78f * sinf(s_phase * 2.0f * (float)M_PI);
                } else if (state == IDLE_FACE_THINKING) {
                    dx = s_current.dx + 0.35f * sinf(slow_s * 1.4f);
                    dy = s_current.dy + 0.08f * cosf(slow_s * 2.1f);
                } else if (pose.gaze_override) {
                    dx = pose.eye_dx[i];
                    dy = pose.eye_dy[i];
                } else {
                    dx = s_current.dx + s_look_dx + s_saccade_dx + s_saccade_dx_eye[i] +
                         s_wander_x + pose.eye_dx[i];
                    dy = s_current.dy + s_look_dy + s_saccade_dy + s_saccade_dy_eye[i] +
                         s_wander_y + pose.eye_dy[i];
                }
                dx = clampf(dx, -1.0f, 1.0f);
                dy = clampf(dy, -1.0f, 1.0f);

                int32_t pupil_ax = (int32_t)(dx * (float)(travel_x > 0 ? travel_x : 0));
                int32_t pupil_ay = (int32_t)(dy * (float)(travel_y > 0 ? travel_y : 0));
                if (pixel_mode) {
                    pupil_ax = quant4(pupil_ax);
                    pupil_ay = quant4(pupil_ay);
                }
                if (!cache->valid || cache->pupil_ax != pupil_ax || cache->pupil_ay != pupil_ay) {
                    cache->pupil_ax = pupil_ax;
                    cache->pupil_ay = pupil_ay;
                    lv_obj_align(pupil, LV_ALIGN_CENTER, pupil_ax, pupil_ay);
                }
            }
        }

        /* X strokes (only visible in ERROR) */
        for (int k = 0; k < 2; k++) {
            lv_obj_t *line = s_face.cross[i][k];
            if (line != NULL) {
                cross_line_apply(line, cache, k, cross_mode, border, eye_ax, eye_ay);
            }
        }

        cache->valid = true;
    }

    /* Update decorative props (completely skipped when hidden). */
    for (int s = 0; s < IDLE_FACE_SPARKLE_CNT; s++) {
        sparkle_apply(s, &pose.sparkle[s]);
    }
    for (int z = 0; z < IDLE_FACE_ZZZ_CNT; z++) {
        zzz_apply(z, &pose.zzz[z]);
    }
    for (int m = 0; m < IDLE_FACE_MOTE_CNT; m++) {
        mote_apply(m, &pose.mote[m]);
    }
}

/* ------------------------------------------------------------------------ */
/* Auto behaviour & skit scheduling                                          */
/* ------------------------------------------------------------------------ */

static void schedule_next_blink(uint32_t now)
{
    const uint32_t span = IDLE_FACE_BLINK_MAX_MS - IDLE_FACE_BLINK_MIN_MS;
    const uint32_t shrink =
        (uint32_t)((float)span * IDLE_FACE_DROWSY_BLINK_SPEEDUP * s_drowsy);
    const uint32_t hi = (shrink < span) ? (IDLE_FACE_BLINK_MAX_MS - shrink)
                                        : IDLE_FACE_BLINK_MIN_MS;
    s_next_blink_ms = now + rand_between(IDLE_FACE_BLINK_MIN_MS, hi);
}

static void schedule_next_skit(uint32_t now, bool first)
{
    uint32_t min_ms = first ? IDLE_FACE_SKIT_FIRST_MIN_MS : IDLE_FACE_SKIT_MIN_MS;
    uint32_t max_ms = first ? IDLE_FACE_SKIT_FIRST_MAX_MS : IDLE_FACE_SKIT_MAX_MS;
    if (s_cfg.mood == IDLE_MOOD_CALM) {
        min_ms = (uint32_t)((float)min_ms * 2.6f);
        max_ms = (uint32_t)((float)max_ms * 2.6f);
    } else if (s_cfg.mood == IDLE_MOOD_LIVELY) {
        min_ms = (uint32_t)((float)min_ms * 0.6f);
        max_ms = (uint32_t)((float)max_ms * 0.6f);
    }
    s_next_skit_ms = now + rand_between(min_ms, max_ms);
}

static void schedule_next_dilate(uint32_t now)
{
    s_next_dilate_ms = now + rand_between(IDLE_FACE_DILATE_MIN_MS, IDLE_FACE_DILATE_MAX_MS);
}

static void schedule_next_look(uint32_t now)
{
    s_next_look_ms = now + rand_between(IDLE_FACE_LOOK_MIN_MS, IDLE_FACE_LOOK_MAX_MS);
}

static void schedule_next_saccade(uint32_t now)
{
    s_next_saccade_ms = now + rand_between(IDLE_FACE_SACCADE_MIN_MS, IDLE_FACE_SACCADE_MAX_MS);
}

static bool state_allows_idle_antics(idle_face_state_t state)
{
    return state == IDLE_FACE_NORMAL;
}

static void override_expire_due(uint32_t now)
{
    if (!s_override_active || (int32_t)(now - s_override_until_ms) < 0) {
        return;
    }

    s_override_active = false;
    const idle_face_state_t restore = s_state_before_override;
    if (restore != s_state) {
        s_state = restore;
        (void)sys_event_post_to(IDLE_FACE_EVENT, IDLE_FACE_EVENT_STATE_CHANGED,
                                &s_state, sizeof(s_state));
    }
}

static uint32_t skit_duration_for(idle_skit_t pick)
{
    switch (pick) {
    case SKIT_WINK:         return rand_between(1750, 2250);
    case SKIT_CURIOUS_TILT: return rand_between(2500, 3200);
    case SKIT_CHASE_FLY:    return rand_between(3900, 4700);
    case SKIT_GIGGLE:       return rand_between(2100, 2600);
    case SKIT_PEEK_SCAN:    return rand_between(2900, 3600);
    case SKIT_SNEEZE:       return rand_between(2450, 2850);
    case SKIT_EYE_ROLL:     return rand_between(2200, 2700);
    case SKIT_STARRY_JOY:   return rand_between(2400, 3000);
    case SKIT_EUREKA:       return rand_between(2800, 3400);
    case SKIT_DOZE_JOLT:    return rand_between(3400, 4100);
    default:                return 2200;
    }
}

static void launch_skit(uint32_t now, idle_skit_t pick)
{
    const uint32_t dur = skit_duration_for(pick);
    s_prev_skit = s_last_skit;
    s_last_skit = pick;
    s_skit = pick;
    s_skit_from_ms = now;
    s_skit_dur_ms = dur;
    s_skit_side = (int)(esp_random() & 1u);
    schedule_next_skit(now + dur, false);

    SYS_LOGD(TAG, "idle skit %d (side=%d) for %u ms (drowsy %u%%)",
             (int)pick, s_skit_side, (unsigned)dur, (unsigned)(s_drowsy * 100.0f));
}

/** Pick and launch a playful mini-skit without repeating the recent two. */
static void start_skit(uint32_t now)
{
    /* Weighted pool: the most charming skits appear slightly more often. */
    static const idle_skit_t k_pool[] = {
        SKIT_WINK,
        SKIT_WINK,
        SKIT_CURIOUS_TILT,
        SKIT_CURIOUS_TILT,
        SKIT_CHASE_FLY,
        SKIT_CHASE_FLY,
        SKIT_GIGGLE,
        SKIT_GIGGLE,
        SKIT_PEEK_SCAN,
        SKIT_SNEEZE,
        SKIT_EYE_ROLL,
        SKIT_STARRY_JOY,
        SKIT_EUREKA,
        SKIT_DOZE_JOLT,
    };

    const bool focus_work = idle_face_ambient_focus_active() && !idle_face_ambient_focus_break();
    const bool focus_break = idle_face_ambient_focus_active() && idle_face_ambient_focus_break();
    bool all_done = false;
    bool has_overdue = false;
    idle_face_ambient_todo_flags(&all_done, &has_overdue);

    idle_skit_t pick = SKIT_WINK;
    if ((s_drowsy + idle_face_ambient_drowsy_bias()) >= 0.55f &&
        (esp_random() % 100u) < 35u && s_last_skit != SKIT_DOZE_JOLT) {
        pick = SKIT_DOZE_JOLT;
    } else if ((focus_break || all_done) && (esp_random() % 100u) < 40u) {
        pick = (esp_random() & 1u) ? SKIT_STARRY_JOY : SKIT_GIGGLE;
    } else {
        for (int tries = 0; tries < 12; tries++) {
            const idle_skit_t cand = k_pool[esp_random() % (sizeof(k_pool) / sizeof(k_pool[0]))];
            if ((s_cfg.mood == IDLE_MOOD_CALM || focus_work) &&
                (cand == SKIT_SNEEZE || cand == SKIT_EYE_ROLL || cand == SKIT_GIGGLE)) {
                continue;
            }
            if (cand != s_last_skit && cand != s_prev_skit) {
                pick = cand;
                break;
            }
            pick = cand;
        }
    }

    launch_skit(now, pick);
}

static void tick_behaviour(uint32_t now)
{
    override_expire_due(now);

    const idle_face_state_t base = s_override_active ? s_override_state : s_state;
    const bool idle_ok = state_allows_idle_antics(base) && !s_override_active;

    /* End active skit on timeout or preemption. */
    if (s_skit != SKIT_NONE) {
        if (!idle_ok || (now - s_skit_from_ms) >= s_skit_dur_ms) {
            s_skit = SKIT_NONE;
            schedule_next_blink(now);
            schedule_next_look(now);
        }
    }

    if (!idle_ok || s_skit != SKIT_NONE) {
        s_look_dx_target = 0.0f;
        s_look_dy_target = 0.0f;
        s_saccade_dx = 0.0f;
        s_saccade_dy = 0.0f;
        s_blink_until_ms = 0;
        return;
    }

    /* Finish an in-flight blink first. */
    if (s_blink_until_ms != 0 && now >= s_blink_until_ms) {
        s_blink_until_ms = 0;
        s_settle_from_ms = now;
        if ((esp_random() % 100u) < IDLE_FACE_BLINK_DOUBLE_PCT) {
            s_next_blink_ms = now + IDLE_FACE_BLINK_DOUBLE_MS;
        } else {
            schedule_next_blink(now);
        }
    }

    /* Finish or chain a 2-D glance. */
    if (s_look_until_ms != 0 && now >= s_look_until_ms) {
        s_look_until_ms = 0;
        if (((esp_random() % 100u) < IDLE_FACE_LOOK_DOUBLE_PCT) &&
            (s_look_dx_target > 0.2f || s_look_dx_target < -0.2f)) {
            s_look_dx_target = -s_look_dx_target * (0.55f + (float)rand_between(0, 3000) / 10000.0f);
            s_look_dy_target = (float)((int32_t)rand_between(0, 801) - 450) / 1000.0f;
            s_look_until_ms = now + rand_between(IDLE_FACE_LOOK_HOLD_MIN_MS,
                                                 IDLE_FACE_LOOK_HOLD_MAX_MS);
            schedule_next_look(now + IDLE_FACE_LOOK_HOLD_MAX_MS);
        } else {
            s_look_dx_target = 0.0f;
            s_look_dy_target = 0.0f;
            schedule_next_look(now);
        }
    }

    /* Micro-saccade with per-eye arrival skew. */
    if (s_saccade_hold_ms != 0) {
        if ((now - s_saccade_from_ms) >= s_saccade_hold_ms) {
            s_saccade_hold_ms = 0;
        }
    }
    if (s_saccade_hold_ms == 0 && s_next_saccade_ms != 0 &&
        (int32_t)(now - s_next_saccade_ms) >= 0) {
        s_saccade_dx = (float)((int32_t)rand_between(0, 241) - 120) / 1000.0f;
        s_saccade_dy = (float)((int32_t)rand_between(0, 201) - 100) / 1000.0f;
        s_saccade_hold_ms = rand_between(220, 680);
        s_saccade_from_ms = now;
        s_saccade_skew_eye = (int)(esp_random() & 1u);
        s_saccade_skew_ms = rand_between(IDLE_FACE_SACCADE_SKEW_MIN_MS,
                                         IDLE_FACE_SACCADE_SKEW_MAX_MS);
        schedule_next_saccade(now);
    }

    /* Trigger blink (full, partial squint, slow, or asymmetric). */
    if (s_blink_until_ms == 0 && (int32_t)(now - s_next_blink_ms) >= 0) {
        uint32_t duration;
        if ((esp_random() % 100u) < IDLE_FACE_BLINK_SLOW_PCT) {
            duration = rand_between(IDLE_FACE_BLINK_SLOW_MIN_MS, IDLE_FACE_BLINK_SLOW_MAX_MS);
        } else {
            duration = rand_between(IDLE_FACE_BLINK_DUR_MIN_MS, IDLE_FACE_BLINK_DUR_MAX_MS);
        }
        duration += (uint32_t)((float)duration * IDLE_FACE_DROWSY_BLINK_LONGER * s_drowsy);

        s_blink_depth = ((esp_random() % 100u) < IDLE_FACE_BLINK_PARTIAL_PCT)
                            ? (IDLE_FACE_BLINK_PARTIAL_MIN +
                               (float)rand_between(0, (uint32_t)(IDLE_FACE_BLINK_PARTIAL_SPAN * 1000.0f)) /
                                   1000.0f)
                            : 1.0f;

        s_eye_lid[0] = s_blink_depth;
        s_eye_lid[1] = s_blink_depth;
        if ((esp_random() % 100u) < IDLE_FACE_BLINK_ASYM_PCT) {
            const float skew = (float)rand_between(0, (uint32_t)(IDLE_FACE_BLINK_ASYM_MAX * 1000.0f)) /
                               1000.0f;
            const float deeper = clampf(s_blink_depth + skew, IDLE_FACE_BLINK_PARTIAL_MIN, 1.0f);
            const float shallower = clampf(s_blink_depth - skew, IDLE_FACE_BLINK_PARTIAL_MIN, 1.0f);
            if ((esp_random() & 1u) != 0u) {
                s_eye_lid[0] = deeper;
                s_eye_lid[1] = shallower;
            } else {
                s_eye_lid[0] = shallower;
                s_eye_lid[1] = deeper;
            }
        }

        s_blink_until_ms = now + duration;
        schedule_next_blink(now + duration);
    }

    /* Trigger 2-D glance (horizontal + vertical aim). */
    if (s_blink_until_ms == 0 && s_look_until_ms == 0 &&
        (int32_t)(now - s_next_look_ms) >= 0) {
        s_look_dx_target = ((esp_random() & 1u) ? -1.0f : 1.0f) *
                           (0.65f + (float)rand_between(0, 3000) / 10000.0f);
        s_look_dy_target = (float)((int32_t)rand_between(0, 951) - 520) / 1000.0f;
        const uint32_t hold = rand_between(IDLE_FACE_LOOK_HOLD_MIN_MS, IDLE_FACE_LOOK_HOLD_MAX_MS);
        s_look_until_ms = now + hold;
        schedule_next_look(now + hold);
    }

    /* Trigger playful mini-skit when eyes are not mid-blink or mid-nod. */
    if (s_blink_until_ms == 0 && !nod_running() && !perk_running() &&
        s_next_skit_ms != 0 && (int32_t)(now - s_next_skit_ms) >= 0) {
        s_look_until_ms = 0;
        s_look_dx_target = 0.0f;
        s_look_dy_target = 0.0f;
        start_skit(now);
        return;
    }

    /* Attention perk reflex. */
    if (!perk_running() && s_blink_until_ms == 0 && s_look_until_ms == 0 &&
        s_skit == SKIT_NONE && !nod_running()) {
        if (s_next_perk_ms == 0) {
            s_next_perk_ms = now + rand_between(IDLE_FACE_PERK_MIN_MS, IDLE_FACE_PERK_MAX_MS);
        } else if ((int32_t)(now - s_next_perk_ms) >= 0) {
            s_perk_from_ms = now;
            s_next_perk_ms = now + rand_between(IDLE_FACE_PERK_MIN_MS, IDLE_FACE_PERK_MAX_MS);
            SYS_LOGD(TAG, "attention perk");
        }
    }
}

static idle_face_state_t effective_state(void)
{
    if (s_blink_until_ms != 0) {
        return IDLE_FACE_BLINK;
    }
    if (s_override_active) {
        return s_override_state;
    }
    return s_state;
}

/* ------------------------------------------------------------------------ */
/* Automatic expressions (requirement 11.2 trigger column)                   */
/* ------------------------------------------------------------------------ */

typedef struct {
    const char *notification;
    idle_face_state_t state;
    uint32_t duration_ms;
} idle_trigger_t;

static const idle_trigger_t s_triggers[] = {
    { "wifi_connected", IDLE_FACE_HAPPY,     2500 },
    { "wifi_failed",    IDLE_FACE_ERROR,     3500 },
    { "net_offline",    IDLE_FACE_SLEEPY,    4000 },
    { "net_online",     IDLE_FACE_HAPPY,     1800 },
    { "todo_done",      IDLE_FACE_HAPPY,     2000 },
    { "sync_started",   IDLE_FACE_SYNCING,   9000 },
    { "sync_done",      IDLE_FACE_HAPPY,     1500 },
    { "widget_done",    IDLE_FACE_HAPPY,     1500 },
    { "todo_due",       IDLE_FACE_LISTENING, 4500 },
    { "focus_done",     IDLE_FACE_HAPPY,     4500 },
    /* Remote expression triggers (e.g. POST /api/v1/device/control). */
    { "face_normal",    IDLE_FACE_NORMAL,    2500 },
    { "face_happy",     IDLE_FACE_HAPPY,     4000 },
    { "face_sleepy",    IDLE_FACE_SLEEPY,    4500 },
    { "face_error",     IDLE_FACE_ERROR,     3500 },
    { "face_syncing",   IDLE_FACE_SYNCING,   4500 },
    { "face_thinking",  IDLE_FACE_THINKING,  4500 },
    { "face_listening", IDLE_FACE_LISTENING, 4500 },
    { "face_speaking",  IDLE_FACE_SPEAKING,  4500 },
};

static void notify_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)id;

    const sys_notify_t *note = (const sys_notify_t *)data;
    if (note == NULL) {
        return;
    }

    for (size_t i = 0; i < sizeof(s_triggers) / sizeof(s_triggers[0]); i++) {
        if (strcmp(note->name, s_triggers[i].notification) != 0) {
            continue;
        }
        SYS_LOGD(TAG, "trigger '%s' -> state %d for %u ms", note->name,
                 (int)s_triggers[i].state, (unsigned)s_triggers[i].duration_ms);
        (void)idle_face_express(s_triggers[i].state, s_triggers[i].duration_ms);
        return;
    }
}

/* ------------------------------------------------------------------------ */
/* Timer & main tick                                                         */
/* ------------------------------------------------------------------------ */

static void face_animator_set_running(bool running)
{
    if (s_face.timer == NULL) {
        return;
    }
    if (running) {
        lv_timer_resume(s_face.timer);
    } else {
        lv_timer_pause(s_face.timer);
    }
}

static void face_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    (void)idle_face_tick((uint32_t)sys_time_ms());
}

esp_err_t idle_face_tick(uint32_t now_ms)
{
    if (!s_attached) {
        return ESP_ERR_INVALID_STATE;
    }

    load_config_if_dirty();
    idle_face_touch_tick(now_ms, s_fg_color);
    tick_behaviour(now_ms);

    const idle_face_state_t want = effective_state();
    if (want != s_xfade.target) {
        begin_xfade(want);
        if (want == IDLE_FACE_ERROR) {
            s_shake_from_ms = now_ms;
        }
        SYS_LOGD(TAG, "state -> %d", (int)want);
    }

    static uint32_t s_prev_now;
    uint32_t dt_ms = now_ms - s_prev_now;
    s_prev_now = now_ms;
    if (dt_ms == 0 || dt_ms > 250) {
        dt_ms = IDLE_FACE_TICK_MS;
    }

    update_xfade(dt_ms);

    /* Smooth 2-D glance & micro-saccade release. */
    s_look_dx += (s_look_dx_target - s_look_dx) * IDLE_FACE_LOOK_GAIN;
    s_look_dy += (s_look_dy_target - s_look_dy) * IDLE_FACE_LOOK_GAIN;
    if (s_saccade_hold_ms == 0) {
        s_saccade_dx = xfade_value(s_saccade_dx, 0.0f, 0.20f, 0.002f);
        s_saccade_dy = xfade_value(s_saccade_dy, 0.0f, 0.20f, 0.002f);
    }

    /* Per-eye saccade skew. */
    if (s_saccade_skew_ms > 0) {
        const float remain = (float)s_saccade_skew_ms / (float)IDLE_FACE_SACCADE_SKEW_MAX_MS;
        s_saccade_dx_eye[s_saccade_skew_eye] =
            s_saccade_dx * IDLE_FACE_SACCADE_SKEW * remain;
        s_saccade_dy_eye[s_saccade_skew_eye] =
            s_saccade_dy * IDLE_FACE_SACCADE_SKEW * remain;
        s_saccade_dx_eye[1 - s_saccade_skew_eye] = 0.0f;
        s_saccade_dy_eye[1 - s_saccade_skew_eye] = 0.0f;
        const uint32_t step = (dt_ms < s_saccade_skew_ms) ? dt_ms : s_saccade_skew_ms;
        s_saccade_skew_ms -= step;
    } else {
        s_saccade_dx_eye[0] = 0.0f;
        s_saccade_dy_eye[0] = 0.0f;
        s_saccade_dx_eye[1] = 0.0f;
        s_saccade_dy_eye[1] = 0.0f;
    }

    /* Slow drowsiness accumulation (skits do NOT reset it). */
    const bool neutral_face =
        state_allows_idle_antics(s_override_active ? s_override_state : s_state) &&
        !s_override_active;

    if (neutral_face) {
        s_drowsy += (float)dt_ms / (float)IDLE_FACE_DROWSY_RISE_MS;
        if (s_drowsy > 1.0f) {
            s_drowsy = 1.0f;
        }
    } else {
        s_drowsy -= (float)dt_ms / (float)IDLE_FACE_DROWSY_FALL_MS;
        if (s_drowsy < 0.0f) {
            s_drowsy = 0.0f;
        }
    }

    /* Drowsy nod once drowsiness is high. */
    if (!nod_running() && neutral_face && s_blink_until_ms == 0 && s_look_until_ms == 0 &&
        s_skit == SKIT_NONE && !perk_running()) {
        if (s_next_nod_ms == 0) {
            s_next_nod_ms = now_ms + rand_between(IDLE_FACE_NOD_MIN_MS, IDLE_FACE_NOD_MAX_MS);
        } else if ((int32_t)(now_ms - s_next_nod_ms) >= 0) {
            if (s_drowsy >= IDLE_FACE_NOD_MIN_DROWSY &&
                (esp_random() % 100u) < IDLE_FACE_NOD_PCT) {
                s_nod_dur_ms = rand_between(IDLE_FACE_NOD_DUR_MIN_MS, IDLE_FACE_NOD_DUR_MAX_MS);
                s_nod_from_ms = now_ms;
                s_blink_until_ms = 0;
                schedule_next_blink(now_ms + s_nod_dur_ms + IDLE_FACE_BLINK_MIN_MS);
                SYS_LOGD(TAG, "drowsy nod for %u ms (drowsy %u%%)",
                         (unsigned)s_nod_dur_ms, (unsigned)(s_drowsy * 100.0f));
            }
            s_next_nod_ms = now_ms + rand_between(IDLE_FACE_NOD_MIN_MS, IDLE_FACE_NOD_MAX_MS);
        }
    }

    /* Continuous gaze wander (two incommensurate Lissajous axes). */
    const float slow_s = (float)now_ms * 0.001f;
    const float wander_gate = (neutral_face && s_skit == SKIT_NONE) ? 1.0f : 0.0f;
    const float wander_x_want =
        IDLE_FACE_WANDER_X * wander_gate * (0.7f * sinf(slow_s * 0.32f) + 0.3f * sinf(slow_s * 0.51f));
    const float wander_y_want =
        IDLE_FACE_WANDER_Y * wander_gate * (0.6f * sinf(slow_s * 0.24f) + 0.4f * sinf(slow_s * 0.43f));
    s_wander_x = xfade_value(s_wander_x, wander_x_want, 0.08f, 0.002f);
    s_wander_y = xfade_value(s_wander_y, wander_y_want, 0.08f, 0.002f);

    /* Pupil dilation walk. */
    if (s_next_dilate_ms == 0 || (int32_t)(now_ms - s_next_dilate_ms) >= 0) {
        if ((esp_random() & 1u) != 0u) {
            s_pupil_scale_target = IDLE_FACE_PUPIL_WIDE_MIN +
                                   (float)rand_between(0, 110) / 1000.0f;
        } else {
            s_pupil_scale_target = IDLE_FACE_PUPIL_NARROW_MIN +
                                   (float)rand_between(0, 70) / 1000.0f;
        }
        schedule_next_dilate(now_ms);
    }
    s_pupil_scale = xfade_value(s_pupil_scale, s_pupil_scale_target, IDLE_FACE_DILATE_GAIN, 0.001f);

    /* Organic breathing clock. */
    s_breath_ms += dt_ms;
    if (s_breath_ms >= s_breath_period_ms) {
        s_breath_ms = 0;
        schedule_breath(now_ms);
    }

    /* Phase clock for SYNCING orbit & SPEAKING rhythmic arcs. */
    float cycles_per_ms = 0.0f;
    if (want == IDLE_FACE_SYNCING) {
        cycles_per_ms = 1.0f / (float)IDLE_FACE_SYNC_PERIOD_MS;
    } else if (want == IDLE_FACE_SPEAKING) {
        cycles_per_ms = 1.0f / (float)IDLE_FACE_TALK_PERIOD_MS;
    }
    s_phase += (float)dt_ms * cycles_per_ms;
    while (s_phase >= 1.0f) {
        s_phase -= 1.0f;
    }

    apply_params(now_ms);
    idle_face_ambient_tick(now_ms, s_fg_color);
    idle_face_voice_tick(now_ms, s_fg_color);

    /* Dynamic frame-rate throttling: 33ms active, 50ms normal idle, 80ms deep drowsy. */
    if (s_face.timer != NULL) {
        const bool high_fps =
            s_override_active ||
            (s_state != IDLE_FACE_NORMAL) ||
            (s_xfade.target != s_state) ||
            (s_xfade.elapsed_ms < s_xfade.duration_ms) ||
            (s_skit != SKIT_NONE) ||
            (s_blink_until_ms != 0) ||
            s_wake_active ||
            s_wake_confirm_active ||
            idle_face_touch_is_active() ||
            idle_face_voice_is_active() ||
            idle_face_ambient_is_active_anim();

        uint32_t want_period = 50;
        if (high_fps) {
            want_period = IDLE_FACE_TICK_MS;
        } else if ((s_drowsy + idle_face_ambient_drowsy_bias()) >= 0.75f &&
                   s_blink_until_ms == 0 && !nod_running() &&
                   s_saccade_hold_ms == 0 && s_look_until_ms == 0) {
            want_period = 80;
        }
        if (want_period != s_timer_period_ms) {
            s_timer_period_ms = want_period;
            lv_timer_set_period(s_face.timer, want_period);
        }
    }
    return ESP_OK;
}

void idle_face_trigger_skit(idle_skit_t skit)
{
    if (skit <= SKIT_NONE || skit >= SKIT_MAX) {
        return;
    }
    if (s_override_active || s_state != IDLE_FACE_NORMAL) {
        return;
    }
    launch_skit(now_ms32(), skit);
}

void idle_face_clear_drowsy(void)
{
    s_drowsy = 0.0f;
}

void idle_face_wake_nudge(void)
{
    s_drowsy = 0.0f;
    s_perk_from_ms = now_ms32();
}

void idle_face_begin_wake_confirm(uint32_t now_ms)
{
    s_wake_confirm_active = true;
    s_wake_confirm_from_ms = now_ms;
    s_drowsy = 0.0f;
}

bool idle_face_wake_confirm_active(void)
{
    return s_wake_confirm_active;
}

/* ------------------------------------------------------------------------ */
/* Public state control                                                      */
/* ------------------------------------------------------------------------ */

static void reset_idle_layers(uint32_t now, bool first_skit)
{
    s_skit = SKIT_NONE;
    s_drowsy = 0.0f;
    s_blink_until_ms = 0;
    s_look_until_ms = 0;
    s_look_dx_target = 0.0f;
    s_look_dy_target = 0.0f;
    s_perk_from_ms = 0;
    s_settle_from_ms = 0;
    s_shake_from_ms = 0;
    s_eye_lid[0] = 1.0f;
    s_eye_lid[1] = 1.0f;
    s_nod_from_ms = 0;
    s_saccade_skew_ms = 0;
    s_next_perk_ms = now + rand_between(IDLE_FACE_PERK_MIN_MS, IDLE_FACE_PERK_MAX_MS);
    schedule_next_blink(now);
    schedule_next_look(now);
    schedule_next_saccade(now);
    schedule_next_skit(now, first_skit);
    schedule_next_dilate(now);
}

esp_err_t idle_face_set_state(idle_face_state_t state)
{
    if (state >= IDLE_FACE_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_state == state && !s_override_active) {
        return ESP_OK;
    }

    s_override_active = false;
    s_state = state;
    s_motion_active = false;
    s_wake_active = false;

    const uint32_t now = now_ms32();
    reset_idle_layers(now, false);
    if (state == IDLE_FACE_ERROR) {
        s_shake_from_ms = now;
    }

    SYS_LOGD(TAG, "state -> %d", (int)state);
    (void)sys_event_post_to(IDLE_FACE_EVENT, IDLE_FACE_EVENT_STATE_CHANGED,
                            &s_state, sizeof(s_state));
    return ESP_OK;
}

idle_face_state_t idle_face_get_state(void)
{
    return s_state;
}

esp_err_t idle_face_express(idle_face_state_t state, uint32_t duration_ms)
{
    if (state >= IDLE_FACE_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    if (duration_ms == 0) {
        duration_ms = IDLE_FACE_EXPRESS_DEFAULT_MS;
    }

    if (!s_override_active) {
        s_state_before_override = s_state;
    }
    const uint32_t now = now_ms32();
    s_override_active = true;
    s_override_state = state;
    s_override_until_ms = now + duration_ms;

    s_skit = SKIT_NONE;
    s_drowsy = 0.0f;
    s_perk_from_ms = 0;
    s_settle_from_ms = 0;
    s_eye_lid[0] = 1.0f;
    s_eye_lid[1] = 1.0f;
    s_nod_from_ms = 0;
    s_saccade_skew_ms = 0;
    if (state == IDLE_FACE_ERROR) {
        s_shake_from_ms = now;
    }

    (void)sys_event_post_to(IDLE_FACE_EVENT, IDLE_FACE_EVENT_STATE_CHANGED,
                            &state, sizeof(state));
    return ESP_OK;
}

esp_err_t idle_face_standby_enter(void)
{
    override_expire_due(now_ms32());
    if (s_state != IDLE_FACE_NORMAL || s_override_active) {
        SYS_LOGD(TAG, "standby enter refused (state=%d override=%d)", (int)s_state,
                 (int)s_override_active);
        return ESP_ERR_INVALID_STATE;
    }

    const uint32_t now = now_ms32();
    s_override_active = false;
    s_wake_active = false;
    begin_motion(now, IDLE_FACE_SLEEP_MS, 1.0f, 1.0f);

    s_wander_x = 0.0f;
    s_wander_y = 0.0f;
    reset_idle_layers(now, true);

    (void)sys_event_post_to(IDLE_FACE_EVENT, IDLE_FACE_EVENT_STATE_CHANGED,
                            &s_state, sizeof(s_state));
    SYS_LOGD(TAG, "standby enter (live expressive face)");
    return ESP_OK;
}

esp_err_t idle_face_standby_exit(void)
{
    override_expire_due(now_ms32());
    if (s_override_active) {
        return ESP_ERR_INVALID_STATE;
    }

    const uint32_t now = now_ms32();
    s_wake_from_ms = now;
    s_wake_active = true;
    s_motion_active = false;

    s_state = IDLE_FACE_NORMAL;
    reset_idle_layers(now, false);
    schedule_next_blink(now + IDLE_FACE_WAKE_MS);

    (void)sys_event_post_to(IDLE_FACE_EVENT, IDLE_FACE_EVENT_STATE_CHANGED,
                            &s_state, sizeof(s_state));
    SYS_LOGD(TAG, "standby exit (eyes opening)");
    return ESP_OK;
}

esp_err_t idle_face_set_brightness(uint8_t percent)
{
    return th_bsp_set_brightness(percent);
}

bool idle_face_is_attached(void)
{
    return s_attached;
}

/* ------------------------------------------------------------------------ */
/* Construction (all objects created once, zero runtime allocation)          */
/* ------------------------------------------------------------------------ */

static esp_err_t build_cross_lines(lv_obj_t *parent, lv_obj_t *out[2],
                                   lv_point_precise_t points[2][2])
{
    for (int k = 0; k < 2; k++) {
        out[k] = lv_line_create(parent);
        if (out[k] == NULL) {
            return ESP_ERR_NO_MEM;
        }

        if (k == 0) {
            points[k][0] = (lv_point_precise_t){ .x = 0, .y = 0 };
            points[k][1] = (lv_point_precise_t){ .x = (lv_value_precise_t)s_eye_base_w,
                                                 .y = (lv_value_precise_t)s_eye_base_h };
        } else {
            points[k][0] = (lv_point_precise_t){ .x = (lv_value_precise_t)s_eye_base_w, .y = 0 };
            points[k][1] = (lv_point_precise_t){ .x = 0,
                                                 .y = (lv_value_precise_t)s_eye_base_h };
        }

        lv_line_set_points(out[k], points[k], 2);
        lv_obj_set_style_line_color(out[k], UI_COLOR_IDLE_FG, 0);
        lv_obj_set_style_line_width(out[k], CONFIG_TODOHELPER_IDLE_LINE_WIDTH, 0);
        lv_obj_set_style_line_rounded(out[k], true, 0);
        lv_obj_set_style_line_opa(out[k], LV_OPA_COVER, 0);
        lv_obj_add_flag(out[k], LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(out[k], LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(out[k], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_align(out[k], LV_ALIGN_CENTER, 0, 0);
    }
    return ESP_OK;
}

static esp_err_t build_props(lv_obj_t *canvas)
{
    const int32_t brow_lw = (CONFIG_TODOHELPER_IDLE_LINE_WIDTH > 2)
                                ? (CONFIG_TODOHELPER_IDLE_LINE_WIDTH - 2)
                                : CONFIG_TODOHELPER_IDLE_LINE_WIDTH;

    /* 1. Two curved 3-point white eyebrows */
    for (int i = 0; i < 2; i++) {
        lv_obj_t *b = lv_line_create(canvas);
        if (b == NULL) {
            return ESP_ERR_NO_MEM;
        }
        lv_obj_set_size(b, IDLE_FACE_BROW_BOX_W, IDLE_FACE_BROW_BOX_H);
        lv_obj_set_style_line_color(b, UI_COLOR_IDLE_FG, 0);
        lv_obj_set_style_line_width(b, brow_lw, 0);
        lv_obj_set_style_line_rounded(b, true, 0);
        lv_obj_set_style_line_opa(b, 150, 0);
        lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(b, LV_OBJ_FLAG_CLICKABLE);
        s_face.brow[i] = b;
    }

    /* 2. Three 4-point twinkling white star sparkles (2 crossed strokes each) */
    for (int s = 0; s < IDLE_FACE_SPARKLE_CNT; s++) {
        for (int k = 0; k < 2; k++) {
            lv_obj_t *ln = lv_line_create(canvas);
            if (ln == NULL) {
                return ESP_ERR_NO_MEM;
            }
            lv_obj_set_size(ln, IDLE_FACE_SPARKLE_BOX, IDLE_FACE_SPARKLE_BOX);
            lv_obj_set_style_line_color(ln, UI_COLOR_IDLE_FG, 0);
            lv_obj_set_style_line_width(ln, 4, 0);
            lv_obj_set_style_line_rounded(ln, true, 0);
            lv_obj_set_style_line_opa(ln, LV_OPA_TRANSP, 0);
            lv_obj_add_flag(ln, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(ln, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_remove_flag(ln, LV_OBJ_FLAG_CLICKABLE);
            s_face.sparkle[s][k] = ln;
        }
    }

    /* 3. Two floating vector Z glyphs (4-point polylines, zero font overhead) */
    for (int z = 0; z < IDLE_FACE_ZZZ_CNT; z++) {
        lv_obj_t *ln = lv_line_create(canvas);
        if (ln == NULL) {
            return ESP_ERR_NO_MEM;
        }
        lv_obj_set_size(ln, IDLE_FACE_ZZZ_BOX_W, IDLE_FACE_ZZZ_BOX_H);
        lv_obj_set_style_line_color(ln, UI_COLOR_IDLE_FG, 0);
        lv_obj_set_style_line_width(ln, 4, 0);
        lv_obj_set_style_line_rounded(ln, true, 0);
        lv_obj_set_style_line_opa(ln, LV_OPA_TRANSP, 0);
        lv_obj_add_flag(ln, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(ln, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(ln, LV_OBJ_FLAG_CLICKABLE);
        s_face.zzz[z] = ln;
    }

    /* 4. Three glowing circular motes (firefly + comet trail / curiosity dots) */
    for (int m = 0; m < IDLE_FACE_MOTE_CNT; m++) {
        lv_obj_t *dot = lv_obj_create(canvas);
        if (dot == NULL) {
            return ESP_ERR_NO_MEM;
        }
        lv_obj_remove_style_all(dot);
        lv_obj_set_size(dot, 10, 10);
        lv_obj_set_style_bg_color(dot, UI_COLOR_IDLE_FG, 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_TRANSP, 0);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_add_flag(dot, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(dot, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(dot, LV_OBJ_FLAG_CLICKABLE);
        s_face.mote[m] = dot;
    }

    return ESP_OK;
}

esp_err_t idle_face_attach(lv_obj_t *parent)
{
    if (parent == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_attached) {
        return ESP_OK;
    }

    lv_obj_set_style_pad_all(parent, 0, 0);
    lv_obj_set_style_bg_color(parent, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(parent, LV_OPA_COVER, 0);

    lv_obj_t *canvas = lv_obj_create(parent);
    if (canvas == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(canvas);
    lv_obj_set_size(canvas, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(canvas, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(canvas, LV_OPA_COVER, 0);
    lv_obj_remove_flag(canvas, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(canvas, LV_OBJ_FLAG_CLICKABLE);

    for (int i = 0; i < 2; i++) {
        s_face.eye[i] = lv_obj_create(canvas);
        if (s_face.eye[i] == NULL) {
            return ESP_ERR_NO_MEM;
        }
        lv_obj_remove_style_all(s_face.eye[i]);
        lv_obj_set_size(s_face.eye[i], s_eye_base_w, s_eye_base_h);
        lv_obj_set_style_bg_opa(s_face.eye[i], LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_color(s_face.eye[i], UI_COLOR_IDLE_FG, 0);
        lv_obj_set_style_border_width(s_face.eye[i], CONFIG_TODOHELPER_IDLE_LINE_WIDTH, 0);
        lv_obj_set_style_border_side(s_face.eye[i], LV_BORDER_SIDE_FULL, 0);
        lv_obj_set_style_radius(s_face.eye[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_clip_corner(s_face.eye[i], true, 0);
        lv_obj_set_style_pad_all(s_face.eye[i], 0, 0);
        lv_obj_remove_flag(s_face.eye[i], LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(s_face.eye[i], LV_OBJ_FLAG_CLICKABLE);

        s_face.pupil[i] = lv_obj_create(s_face.eye[i]);
        if (s_face.pupil[i] == NULL) {
            return ESP_ERR_NO_MEM;
        }
        lv_obj_remove_style_all(s_face.pupil[i]);
        lv_obj_set_style_bg_color(s_face.pupil[i], UI_COLOR_IDLE_FG, 0);
        lv_obj_set_style_bg_opa(s_face.pupil[i], LV_OPA_COVER, 0);
        lv_obj_set_style_radius(s_face.pupil[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_remove_flag(s_face.pupil[i], LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(s_face.pupil[i], LV_OBJ_FLAG_CLICKABLE);

        const int32_t lid_w = (int32_t)s_eye_base_w + 64;
        const int32_t lid_h = (int32_t)s_eye_base_h;
        s_face.lid_top[i] = lv_obj_create(s_face.eye[i]);
        s_face.lid_bot[i] = lv_obj_create(s_face.eye[i]);
        if (s_face.lid_top[i] == NULL || s_face.lid_bot[i] == NULL) {
            return ESP_ERR_NO_MEM;
        }
        lv_obj_t *lids[2] = { s_face.lid_top[i], s_face.lid_bot[i] };
        for (int l = 0; l < 2; l++) {
            lv_obj_remove_style_all(lids[l]);
            lv_obj_set_size(lids[l], lid_w, lid_h);
            lv_obj_set_style_bg_color(lids[l], lv_color_black(), 0);
            lv_obj_set_style_bg_opa(lids[l], LV_OPA_COVER, 0);
            lv_obj_set_style_transform_pivot_x(lids[l], lid_w / 2, 0);
            lv_obj_set_style_transform_pivot_y(lids[l], lid_h / 2, 0);
            lv_obj_add_flag(lids[l], LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(lids[l], LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_remove_flag(lids[l], LV_OBJ_FLAG_CLICKABLE);
        }
        lv_obj_set_style_radius(s_face.lid_bot[i], lid_w / 4, 0);

        if (build_cross_lines(canvas, s_face.cross[i], s_cross_points[i]) != ESP_OK) {
            return ESP_ERR_NO_MEM;
        }
    }

    if (build_props(canvas) != ESP_OK) {
        return ESP_ERR_NO_MEM;
    }
    if (idle_face_ambient_attach(canvas) != ESP_OK ||
        idle_face_voice_attach(canvas) != ESP_OK ||
        idle_face_touch_attach(canvas) != ESP_OK) {
        return ESP_ERR_NO_MEM;
    }

    s_face.container = canvas;
    s_attached = true;
    load_config_if_dirty();

    memset(s_style_cache, 0, sizeof(s_style_cache));
    memset(s_brow_cache, 0, sizeof(s_brow_cache));
    memset(s_sparkle_cache, 0, sizeof(s_sparkle_cache));
    memset(s_zzz_cache, 0, sizeof(s_zzz_cache));
    memset(s_mote_cache, 0, sizeof(s_mote_cache));

    s_current = *params_for(s_state);
    s_current.arc = 0.0f;
    s_current.cross = 0.0f;
    s_xfade.target = s_state;

    const uint32_t now = now_ms32();
    s_breath_period_ms = rand_between(IDLE_FACE_BREATH_MIN_MS, IDLE_FACE_BREATH_MAX_MS);
    s_breath_ms = rand_between(0, s_breath_period_ms);
    s_phase = (float)rand_between(0, 1000) / 1000.0f;
    reset_idle_layers(now, true);
    apply_params(now);

    s_face.timer = lv_timer_create(face_timer_cb, IDLE_FACE_TICK_MS, NULL);
    if (s_face.timer == NULL) {
        SYS_LOGW(TAG, "animator timer unavailable");
    }

    SYS_LOGI(TAG, "idle face attached (%ux%u eyes, gap %u, 10 playful skits)",
             (unsigned)s_eye_base_w, (unsigned)s_eye_base_h, (unsigned)s_eye_gap);
    return ESP_OK;
}

/* ------------------------------------------------------------------------ */
/* Page + module entry                                                       */
/* ------------------------------------------------------------------------ */

static esp_err_t idle_page_create(lv_obj_t *parent)
{
    return idle_face_attach(parent);
}

static esp_err_t idle_page_on_show(void)
{
    load_config_if_dirty();
    s_wake_confirm_active = false;
    s_timer_period_ms = IDLE_FACE_TICK_MS;
    if (s_face.timer != NULL) {
        lv_timer_set_period(s_face.timer, IDLE_FACE_TICK_MS);
    }
    face_animator_set_running(true);
    (void)idle_face_standby_enter();
    idle_face_touch_on_show();
    idle_face_ambient_on_show();
    idle_face_voice_on_show();
    return ESP_OK;
}

static esp_err_t idle_page_on_hide(void)
{
    s_wake_confirm_active = false;
    idle_face_touch_on_hide();
    idle_face_ambient_on_hide();
    idle_face_voice_on_hide();
    const esp_err_t err = idle_face_standby_exit();
    face_animator_set_running(false);
    return err;
}

static const ui_page_t s_idle_page = {
    .id = UI_PAGE_IDLE_FACE,
    .name = "idle_face",
    .create = idle_page_create,
    .on_show = idle_page_on_show,
    .on_hide = idle_page_on_hide,
};

const void *idle_face_page_descriptor(void)
{
    return &s_idle_page;
}

esp_err_t idle_face_init(void)
{
    esp_err_t err = ui_page_register(&s_idle_page, 1);
    if (err == ESP_ERR_INVALID_STATE) {
        err = ESP_OK;
    }
    if (err != ESP_OK) {
        SYS_LOGE(TAG, "page registration failed: %s", esp_err_to_name(err));
        return err;
    }

    static bool subscribed;
    if (!subscribed) {
        if (sys_notify_subscribe(notify_handler, NULL, NULL) == ESP_OK) {
            subscribed = true;
        } else {
            SYS_LOGW(TAG, "expression triggers unavailable");
        }
    }

    SYS_LOGI(TAG, "ready (%d states, %u triggers, %d skits)", IDLE_FACE_MAX,
             (unsigned)(sizeof(s_triggers) / sizeof(s_triggers[0])),
             (int)(SKIT_MAX - 1));
    return ESP_OK;
}
