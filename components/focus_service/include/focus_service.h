/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file focus_service.h
 * @brief L3 Pomodoro / Focus timer service with NVS daily stats and HTTP API.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_event.h"

#include "sys_utils.h"

#ifdef __cplusplus
extern "C" {
#endif

ESP_EVENT_DECLARE_BASE(FOCUS_EVENT);

typedef enum {
    FOCUS_EVENT_CHANGED = 0,   /**< no payload: state/phase changed */
    FOCUS_EVENT_TICK,          /**< no payload: remaining_sec decremented */
    FOCUS_EVENT_COMPLETED,     /**< payload: focus_completed_t */
} focus_event_id_t;

typedef enum {
    FOCUS_STATE_IDLE = 0,
    FOCUS_STATE_RUNNING,
    FOCUS_STATE_PAUSED,
} focus_state_t;

typedef enum {
    FOCUS_PHASE_WORK = 0,
    FOCUS_PHASE_BREAK,
} focus_phase_t;

#define FOCUS_LABEL_MAX         64
#define FOCUS_DEFAULT_WORK_MIN  25
#define FOCUS_DEFAULT_BREAK_MIN 5

typedef struct {
    focus_state_t state;
    focus_phase_t phase;
    uint32_t total_sec;
    uint32_t remaining_sec;
    uint32_t work_min;
    uint32_t break_min;
    uint32_t todo_id;
    char label[FOCUS_LABEL_MAX];
    uint32_t today_sessions;
    uint32_t today_minutes;
    uint32_t total_sessions;
    /**
     * 内部记账：上面的「今日」计数属于哪一天（YYYYMMDD，0 = 还没拿到日期）。
     *
     * 只用于跨天归零的**内存**判断（R07/R08）：getter 不碰 NVS，日切由 1 Hz
     * tick 比较这个字段完成，真正落盘交给异步 worker。它不参与任何 JSON /
     * HTTP 输出，加在结构体末尾是为了不影响既有字段的偏移。
     */
    int32_t day_key;
} focus_snapshot_t;

typedef struct {
    uint32_t todo_id;
    uint32_t minutes;
    bool was_work;
    char label[FOCUS_LABEL_MAX];
} focus_completed_t;

/** @brief Initialise focus timer state, NVS counters, and HTTP routes. */
esp_err_t focus_service_init(void);

/** @brief Copy current focus state & stats into @p out. */
esp_err_t focus_get_snapshot(focus_snapshot_t *out);

/** @brief Start a work or break session (minutes == 0 uses stored default). */
esp_err_t focus_start(uint32_t minutes, focus_phase_t phase, uint32_t todo_id, const char *label);

/** @brief Toggle between RUNNING and PAUSED. */
esp_err_t focus_pause_toggle(void);

/** @brief Explicitly pause or resume. */
esp_err_t focus_set_paused(bool paused);

/** @brief Stop and reset back to IDLE. */
esp_err_t focus_stop(void);

/** @brief Skip current phase (work -> break, or break -> idle/work). */
esp_err_t focus_skip(void);

/** @brief Update default work/break durations in NVS. */
esp_err_t focus_set_defaults(uint32_t work_min, uint32_t break_min);

/** @brief True when a session is running or paused (for quick UI checks). */
bool focus_is_active(void);

#ifdef __cplusplus
}
#endif
