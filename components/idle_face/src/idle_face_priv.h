/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file idle_face_priv.h
 * @brief Internal shared state, configuration cache, and submodule hooks for idle_face.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"
#include "idle_face.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    IDLE_STYLE_CLASSIC = 0,  /**< hollow white outline + round pupil */
    IDLE_STYLE_CAPSULE = 1,  /**< solid filled rounded block + black rotating lids */
    IDLE_STYLE_PIXEL   = 2,  /**< square corners + 4px quantized grid */
    IDLE_STYLE_CAT     = 3,  /**< vertical slit pupil */
    IDLE_STYLE_MAX
} idle_style_t;

typedef enum {
    IDLE_THEME_WHITE    = 0, /**< #FFFFFF */
    IDLE_THEME_ICE      = 1, /**< #7AD7FF */
    IDLE_THEME_AMBER    = 2, /**< #FFB35C */
    IDLE_THEME_MINT     = 3, /**< #6EE7B7 */
    IDLE_THEME_SEMANTIC = 4, /**< state/focus/weather semantic color */
    IDLE_THEME_MAX
} idle_theme_t;

typedef enum {
    IDLE_INFO_PURE      = 0, /**< pure eyes only (unless focus active) */
    IDLE_INFO_CLOCK     = 1, /**< clock + date + focus companion */
    IDLE_INFO_DASHBOARD = 2, /**< clock + weather + todo + focus companion */
    IDLE_INFO_MAX
} idle_info_mode_t;

typedef enum {
    IDLE_MOOD_CALM   = 0,    /**< office mode: rare skits, no wild antics */
    IDLE_MOOD_NORMAL = 1,    /**< default balanced personality */
    IDLE_MOOD_LIVELY = 2,    /**< frequent playful skits */
    IDLE_MOOD_MAX
} idle_mood_t;

typedef enum {
    SKIT_NONE = 0,
    SKIT_WINK,
    SKIT_CURIOUS_TILT,
    SKIT_CHASE_FLY,
    SKIT_GIGGLE,
    SKIT_PEEK_SCAN,
    SKIT_SNEEZE,
    SKIT_EYE_ROLL,
    SKIT_STARRY_JOY,
    SKIT_EUREKA,
    SKIT_DOZE_JOLT,
    SKIT_MAX,
} idle_skit_t;

typedef struct {
    idle_style_t style;
    idle_theme_t theme;
    idle_info_mode_t info_mode;
    bool touch_interactive;
    idle_mood_t mood;
    bool voice_in_place;
    bool hide_time;
} idle_face_cfg_t;

/** Shared configuration accessor (read-only for submodules, updated on tick). */
const idle_face_cfg_t *idle_face_cfg(void);

/** Core face helpers callable from submodules (always on LVGL task). */
void idle_face_trigger_skit(idle_skit_t skit);
void idle_face_clear_drowsy(void);
void idle_face_wake_nudge(void);
void idle_face_begin_wake_confirm(uint32_t now_ms);
bool idle_face_wake_confirm_active(void);

/* ------------------------------------------------------------------------ */
/* Submodule: Touch Interaction (idle_face_touch.c)                         */
/* ------------------------------------------------------------------------ */

esp_err_t idle_face_touch_attach(lv_obj_t *canvas);
void idle_face_touch_on_show(void);
void idle_face_touch_on_hide(void);
void idle_face_touch_tick(uint32_t now_ms, lv_color_t fg_color);
bool idle_face_touch_is_active(void);
void idle_face_touch_get_gaze(bool *override, float dx[2], float dy[2]);
void idle_face_touch_get_nudge(float *head_x, float *head_y,
                               float *open_mul_l, float *open_mul_r,
                               bool *happy_pat);

/* ------------------------------------------------------------------------ */
/* Submodule: Ambient Info & Context (idle_face_ambient.c)                  */
/* ------------------------------------------------------------------------ */

esp_err_t idle_face_ambient_attach(lv_obj_t *canvas);
void idle_face_ambient_on_show(void);
void idle_face_ambient_on_hide(void);
void idle_face_ambient_mark_dirty(void);
void idle_face_ambient_tick(uint32_t now_ms, lv_color_t fg_color);
int32_t idle_face_ambient_y_offset(void);
bool idle_face_ambient_focus_active(void);
bool idle_face_ambient_focus_break(void);
int idle_face_ambient_weather_code(void);
void idle_face_ambient_todo_flags(bool *all_done_today, bool *has_overdue);
float idle_face_ambient_drowsy_bias(void);
bool idle_face_ambient_is_active_anim(void);

/* ------------------------------------------------------------------------ */
/* Submodule: In-place Voice Overlay & RMS (idle_face_voice.c)              */
/* ------------------------------------------------------------------------ */

esp_err_t idle_face_voice_attach(lv_obj_t *canvas);
void idle_face_voice_on_show(void);
void idle_face_voice_on_hide(void);
void idle_face_voice_tick(uint32_t now_ms, lv_color_t fg_color);
bool idle_face_voice_is_active(void);
float idle_face_voice_smoothed_level(void);

#ifdef __cplusplus
}
#endif
