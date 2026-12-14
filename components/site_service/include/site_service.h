/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file site_service.h
 * @brief L3 service: personal blog feed + GitHub contributions heatmap sync.
 *
 * Pulls GitHub contribution history from <site_url>/data/github-contributions.json
 * and blog posts from <site_url>/data/blog-feed.json (falling back to /rss.xml
 * when the JSON feed returns 404 or is unavailable).
 *
 * All large buffers and JSON trees stay in PSRAM; network fetches run on an
 * on-demand self-deleting worker task so idle internal RAM usage is zero.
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

#define SITE_GH_MAX_DAYS        372
#define SITE_BLOG_MAX_POSTS     16
#define SITE_AVATAR_SIZE        60
#define SITE_AVATAR_BYTES       (SITE_AVATAR_SIZE * SITE_AVATAR_SIZE * 2)
#define SITE_DEFAULT_BASE_URL   ""     /**< empty = unconfigured until set via NVS/Web/API */
#define SITE_DEFAULT_INTERVAL_S 1800   /**< 30 minutes */

ESP_EVENT_DECLARE_BASE(SITE_EVENT);

typedef enum {
    SITE_EVENT_UPDATED = 0,        /**< no payload: read site_get_*() */
    SITE_EVENT_REFRESH_FAILED,     /**< payload: esp_err_t */
} site_event_id_t;

typedef struct {
    char username[32];
    char generated_at[16];         /**< YYYY-MM-DD */
    char from_date[16];            /**< YYYY-MM-DD */
    char to_date[16];              /**< YYYY-MM-DD */
    uint32_t total;                /**< total public contributions in range */
    uint16_t today_count;          /**< latest day contribution count */
    uint16_t streak_current;       /**< current consecutive active days */
    uint16_t streak_longest;       /**< longest consecutive active days */
    uint16_t active_days;          /**< total days with count > 0 */
    uint16_t day_count;            /**< valid days <= SITE_GH_MAX_DAYS */
    uint32_t yyyymmdd[SITE_GH_MAX_DAYS]; /**< e.g. 20261213 */
    uint16_t counts[SITE_GH_MAX_DAYS];
    uint8_t  levels[SITE_GH_MAX_DAYS];   /**< 0..4 */
    int64_t  update_ts;
    bool     valid;
} site_github_data_t;

typedef struct {
    char slug[64];
    char title[128];
    char description[280];
    char category[24];             /**< e.g. "技术" / "生活" */
    char date[16];                 /**< YYYY-MM-DD */
    char url[128];
    bool pinned;
} site_blog_post_t;

typedef struct {
    char site_title[48];
    uint16_t total_posts;
    uint8_t  post_count;
    site_blog_post_t posts[SITE_BLOG_MAX_POSTS];
    int64_t  update_ts;
    bool     from_rss_fallback;
    bool     valid;
} site_blog_data_t;

/** Lightweight summary (~200 B) safe for stack allocation on home page. */
typedef struct {
    char username[32];
    uint32_t gh_total;
    uint16_t gh_today;
    uint16_t gh_streak_current;
    uint16_t gh_active_days;
    bool     gh_valid;
    uint16_t blog_total;
    char latest_title[96];
    char latest_date[16];
    bool     blog_valid;
    bool     refreshing;
    int64_t  last_update_ts;
    uint32_t version;
} site_summary_t;

/** @brief Initialize NVS config, load caches, register HTTP routes and timers. */
esp_err_t site_service_init(void);

/** @brief Schedule a non-blocking refresh on an on-demand worker task. */
esp_err_t site_refresh_async(void);

/** @brief True while a refresh worker is running. */
bool site_is_refreshing(void);

/** @brief Monotonic version incremented whenever cached/live data updates. */
uint32_t site_data_version(void);

/** @brief Copy lightweight summary (safe for small stack buffers). */
esp_err_t site_get_summary(site_summary_t *out);

/** @brief Copy GitHub contribution data (~2.7 KB; caller should use static/PSRAM). */
esp_err_t site_get_github(site_github_data_t *out);

/** @brief Copy blog feed data (~8 KB; caller should use static/PSRAM). */
esp_err_t site_get_blog(site_blog_data_t *out);

/** @brief True when a 52x52 RGB565 avatar is available in PSRAM. */
bool site_has_avatar(void);

/** @brief Copy the 52x52 RGB565 avatar pixels into @p out_buf. */
esp_err_t site_get_avatar_rgb565(uint8_t *out_buf, size_t buf_len,
                                 uint16_t *out_w, uint16_t *out_h);

/** @brief Currently configured base URL (no trailing slash). */
const char *site_get_base_url(void);

/** @brief Validate, persist, and adopt a new base URL, then refresh async. */
esp_err_t site_set_base_url(const char *url);

/** @brief Register /api/v1/site routes on http_router. */
esp_err_t site_service_register_http(void);

#ifdef __cplusplus
}
#endif
