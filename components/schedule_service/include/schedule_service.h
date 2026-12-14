/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file schedule_service.h
 * @brief L3 service: class timetable (WakeUp-compatible) persisted on pinned LittleFS.
 *
 * All large structures stay in PSRAM (`EXT_RAM_BSS_ATTR` or caller PSRAM buffer);
 * no resident background task is spawned (0 idle internal RAM).
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_event.h"

#include "sys_utils.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SCHEDULE_MAX_NODES 14
#define SCHEDULE_MAX_ITEMS 96

ESP_EVENT_DECLARE_BASE(SCHEDULE_EVENT);

typedef enum {
    SCHEDULE_EVENT_CHANGED = 0, /**< no payload */
} schedule_event_id_t;

typedef struct {
    uint16_t start_min; /**< minutes from 00:00, e.g. 08:00 -> 480 */
    uint16_t end_min;   /**< e.g. 08:45 -> 525 */
} schedule_node_t;

typedef struct {
    uint16_t id;
    char name[48];
    char room[32];
    char teacher[24];
    uint8_t day;               /**< 1=Mon .. 7=Sun */
    uint8_t start_node;        /**< 1..SCHEDULE_MAX_NODES */
    uint8_t step;              /**< consecutive periods, 1..6 */
    uint8_t start_week;        /**< 1..30 */
    uint8_t end_week;          /**< 1..30 */
    uint8_t week_type;         /**< 0=all, 1=odd, 2=even */
    uint8_t color_idx;         /**< 0..7 dark-gallery palette index */
    uint16_t custom_start_min; /**< 0 = use nodes[start_node-1].start_min */
    uint16_t custom_end_min;   /**< 0 = use nodes[end_node-1].end_min */
} schedule_item_t;

typedef struct {
    char term_name[48];
    char start_date[12];       /**< "YYYY-MM-DD", Monday of Week 1 */
    uint8_t max_week;          /**< default 20 */
    uint8_t node_count;        /**< 1..SCHEDULE_MAX_NODES, default 12 */
    bool show_weekend;         /**< true = 7 cols, false = 5 cols */
    schedule_node_t nodes[SCHEDULE_MAX_NODES];
    uint16_t item_count;
    schedule_item_t items[SCHEDULE_MAX_ITEMS];
    bool valid;
} schedule_data_t;

/** Lightweight summary (< 200 B) safe for stack allocation on home page / AI context. */
typedef struct {
    int current_week;          /**< <=0 unsynced or before term, >max_week term ended */
    uint8_t today_count;
    bool has_current;
    char current_name[48];
    char current_room[32];
    uint16_t current_end_min;
    bool has_next;
    char next_name[48];
    char next_room[32];
    uint16_t next_start_min;
    uint32_t version;
} schedule_today_summary_t;

/** @brief Initialize schedule service, load pinned schedule.json and register HTTP routes. */
esp_err_t schedule_service_init(void);

/** @brief Copy full schedule snapshot into caller buffer (put caller buffer in PSRAM). */
esp_err_t schedule_get(schedule_data_t *out);

/** @brief Validate, persist to pinned LittleFS, increment version and emit SCHEDULE_EVENT_CHANGED. */
esp_err_t schedule_replace(const schedule_data_t *in);

/** @brief Clear all schedule items, persist and emit SCHEDULE_EVENT_CHANGED. */
esp_err_t schedule_clear(void);

/** @brief Compute current week index (1..max_week+), or 0 when unsynced/unconfigured/not started. */
int schedule_current_week(void);

/** @brief True if @p it is active during @p week (start/end week + odd/even check). */
bool schedule_item_active_in_week(const schedule_item_t *it, int week);

/** @brief Resolve effective [out_start, out_end] minutes for @p it against @p d->nodes. */
void schedule_item_time_range(const schedule_data_t *d, const schedule_item_t *it,
                              uint16_t *out_start, uint16_t *out_end);

/** @brief Lightweight summary for home page calendar card & AI system context. */
esp_err_t schedule_get_today_summary(schedule_today_summary_t *out);

/** @brief Monotonic change counter for UI dirty checking. */
uint32_t schedule_version(void);

/** @brief Whether weekend columns (Sat/Sun) are shown in weekly timetable view. */
bool schedule_get_show_weekend(void);

/** @brief Toggle weekend columns, persist to pinned LittleFS and notify UI/SSE. */
esp_err_t schedule_set_show_weekend(bool show);

#ifdef __cplusplus
}
#endif
