/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file ui_statusbar.c
 * @brief Minimal dark-gallery capsule top bar: WiFi, storage, centred clock,
 *        weather and sync status.
 *
 * Uses pure solid surfaces + 1 px hairline borders (zero shadow/blur) and strict
 * dirty-checking on every label/dot/visibility so the 1 Hz tick never triggers
 * unnecessary full-bar repaints (AGENT.md 9.0.1.1).
 */

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_heap_caps.h"
#include "esp_lv_adapter.h"

#include "ui_core.h"
#include "ui_internal.h"
#include "ui_theme.h"

static lv_obj_t *s_wifi_dot;
static lv_obj_t *s_wifi_label;
static lv_obj_t *s_storage_label;
static lv_obj_t *s_sys_pill;
static lv_obj_t *s_sys_label;
static lv_obj_t *s_time_label;
static lv_obj_t *s_weather_pill;
static lv_obj_t *s_weather_label;
static lv_obj_t *s_sync_pill;
static lv_obj_t *s_sync_dot;
static lv_obj_t *s_sync_label;

static bool s_show_telemetry;
static bool s_clock_seconds;
static bool s_sys_visible;

static char s_wifi_text[32];
static lv_color_t s_wifi_color;
static bool s_wifi_init;

static char s_storage_text[16];
static lv_color_t s_storage_color;
static bool s_storage_init;

static char s_sys_text[32];
static lv_color_t s_sys_color;
static bool s_sys_init;
static int64_t s_sys_last_ms;

static char s_weather_text[64];
static bool s_weather_visible;

static char s_sync_text[32];
static lv_color_t s_sync_color;
static bool s_sync_visible;

static bool s_clock_synced;
static int s_last_sec = -1;
static int s_last_min = -1;
static int s_last_hour = -1;

static lv_obj_t *make_cluster(lv_obj_t *parent)
{
    lv_obj_t *box = lv_obj_create(parent);
    if (box == NULL) {
        return NULL;
    }
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(box, 8, 0);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_CLICKABLE);
    return box;
}

/** Build a compact dark hairline capsule with an optional 6x6 status dot. */
static lv_obj_t *make_pill(lv_obj_t *parent, bool with_dot, lv_obj_t **out_dot,
                           lv_obj_t **out_label)
{
    lv_obj_t *pill = lv_obj_create(parent);
    if (pill == NULL) {
        return NULL;
    }
    lv_obj_remove_style_all(pill);
    lv_obj_set_size(pill, LV_SIZE_CONTENT, 26);
    lv_obj_set_style_bg_color(pill, UI_COLOR_PILL_BG, 0);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(pill, 1, 0);
    lv_obj_set_style_border_color(pill, UI_COLOR_BORDER, 0);
    lv_obj_set_style_border_opa(pill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(pill, 10, 0);
    lv_obj_set_style_pad_ver(pill, 0, 0);
    lv_obj_set_style_pad_column(pill, 6, 0);
    lv_obj_set_flex_flow(pill, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(pill, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(pill, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(pill, LV_OBJ_FLAG_CLICKABLE);

    if (with_dot) {
        lv_obj_t *dot = lv_obj_create(pill);
        if (dot != NULL) {
            lv_obj_remove_style_all(dot);
            lv_obj_set_size(dot, 6, 6);
            lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_color(dot, UI_COLOR_TEXT_MUTED, 0);
            lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
            lv_obj_remove_flag(dot, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_remove_flag(dot, LV_OBJ_FLAG_CLICKABLE);
        }
        if (out_dot != NULL) {
            *out_dot = dot;
        }
    }

    lv_obj_t *label = lv_label_create(pill);
    if (label != NULL) {
        lv_obj_set_style_text_font(label, ui_font(UI_FONT_SMALL), 0);
        lv_obj_set_style_text_color(label, UI_COLOR_TEXT_SUB, 0);
        lv_label_set_text(label, "");
    }
    if (out_label != NULL) {
        *out_label = label;
    }
    return pill;
}

static void pill_set_visible_cached(lv_obj_t *pill, bool *cached, bool visible)
{
    if (pill == NULL || *cached == visible) {
        return;
    }
    *cached = visible;
    if (visible) {
        lv_obj_remove_flag(pill, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(pill, LV_OBJ_FLAG_HIDDEN);
    }
}

static void statusbar_nav_cb(lv_event_t *e)
{
    const ui_page_id_t cur = ui_page_current();
    if (cur == UI_PAGE_IDLE_FACE || cur == UI_PAGE_SPLASH) {
        return;
    }
    const ui_page_id_t target = (ui_page_id_t)(intptr_t)lv_event_get_user_data(e);
    if (target < UI_PAGE_MAX && target != cur) {
        (void)ui_nav_push(target);
    }
}

static void make_nav_clickable(lv_obj_t *obj, ui_page_id_t target)
{
    if (obj == NULL) {
        return;
    }
    lv_obj_add_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(obj, 6);
    lv_obj_set_style_border_color(obj, UI_COLOR_BORDER_STRONG, LV_STATE_PRESSED);
    lv_obj_add_event_cb(obj, statusbar_nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)target);
}

lv_obj_t *ui_statusbar_create(lv_obj_t *parent)
{
    lv_obj_t *bar = lv_obj_create(parent);
    if (bar == NULL) {
        return NULL;
    }

    lv_obj_remove_style_all(bar);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, UI_STATUSBAR_HEIGHT);
    lv_obj_set_style_bg_color(bar, UI_COLOR_BG, 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(bar, 1, 0);
    lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_color(bar, UI_COLOR_BORDER, 0);
    lv_obj_set_style_border_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(bar, 0, 0);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_CLICKABLE);

    s_show_telemetry = sys_config_get_bool_or(SYS_KEY_SHOW_TELEMETRY, false);
    s_clock_seconds = sys_config_get_bool_or(SYS_KEY_CLOCK_SECONDS, false);

    /* Left cluster: WiFi status pill + storage pill + optional system telemetry pill */
    lv_obj_t *left = make_cluster(bar);
    if (left != NULL) {
        lv_obj_set_style_pad_column(left, 6, 0);
        lv_obj_t *wifi_pill = make_pill(left, true, &s_wifi_dot, &s_wifi_label);
        make_nav_clickable(wifi_pill, UI_PAGE_WIFI);
        (void)make_pill(left, false, NULL, &s_storage_label);
        s_sys_pill = make_pill(left, false, NULL, &s_sys_label);
        if (s_sys_pill != NULL) {
            lv_obj_set_style_pad_hor(s_sys_pill, 8, 0);
            s_sys_visible = s_show_telemetry;
            if (!s_show_telemetry) {
                lv_obj_add_flag(s_sys_pill, LV_OBJ_FLAG_HIDDEN);
            }
        }
        lv_obj_align(left, LV_ALIGN_LEFT_MID, UI_PAGE_PAD, 0);
    }

#if CONFIG_ESP_LVGL_ADAPTER_ENABLE_FPS_STATS
    (void)esp_lv_adapter_fps_stats_enable(NULL, true);
#endif

    /* True optical centre: digital clock (tap -> Calendar) */
    s_time_label = lv_label_create(bar);
    if (s_time_label != NULL) {
        lv_obj_set_style_text_font(s_time_label, ui_font(UI_FONT_BODY), 0);
        lv_obj_set_style_text_color(s_time_label, UI_COLOR_TEXT_MUTED, 0);
        lv_label_set_text(s_time_label, UI_STATUS_TIME_UNSYNCED);
        lv_obj_align(s_time_label, LV_ALIGN_CENTER, 0, 0);
        lv_obj_add_flag(s_time_label, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(s_time_label, 10);
        lv_obj_add_event_cb(s_time_label, statusbar_nav_cb, LV_EVENT_CLICKED,
                            (void *)(intptr_t)UI_PAGE_CALENDAR);
    }

    /* Right cluster: compact weather pill + sync pill */
    lv_obj_t *right = make_cluster(bar);
    if (right != NULL) {
        s_weather_pill = make_pill(right, false, NULL, &s_weather_label);
        if (s_weather_pill != NULL) {
            if (s_weather_label != NULL) {
                lv_obj_set_style_max_width(s_weather_label, 148, 0);
                lv_label_set_long_mode(s_weather_label, LV_LABEL_LONG_MODE_DOTS);
            }
            make_nav_clickable(s_weather_pill, UI_PAGE_WEATHER);
            lv_obj_add_flag(s_weather_pill, LV_OBJ_FLAG_HIDDEN);
        }
        s_sync_pill = make_pill(right, true, &s_sync_dot, &s_sync_label);
        if (s_sync_pill != NULL) {
            make_nav_clickable(s_sync_pill, UI_PAGE_TODO);
            lv_obj_add_flag(s_sync_pill, LV_OBJ_FLAG_HIDDEN);
        }
        lv_obj_align(right, LV_ALIGN_RIGHT_MID, -UI_PAGE_PAD, 0);
    }

    return bar;
}

esp_err_t ui_statusbar_refresh(void)
{
    if (s_time_label == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    sys_status_t st;
    if (sys_status_get(&st) != ESP_OK) {
        return ESP_FAIL;
    }

    if (!ui_lock(-1)) {
        return ESP_ERR_TIMEOUT;
    }

    /* ---- WiFi ---- */
    if (s_wifi_label != NULL) {
        char text[32];
        lv_color_t dot_color;
        if (st.wifi_connected) {
            snprintf(text, sizeof(text), "WiFi %d", (int)st.wifi_rssi);
            dot_color = UI_COLOR_SUCCESS;
        } else if (st.wifi_connecting) {
            strlcpy(text, "连接中", sizeof(text));
            dot_color = UI_COLOR_WARNING;
        } else {
            strlcpy(text, "未连接", sizeof(text));
            dot_color = UI_COLOR_TEXT_MUTED;
        }
        if (!s_wifi_init || strcmp(text, s_wifi_text) != 0) {
            strlcpy(s_wifi_text, text, sizeof(s_wifi_text));
            lv_label_set_text(s_wifi_label, s_wifi_text);
        }
        if (!s_wifi_init || !lv_color_eq(dot_color, s_wifi_color)) {
            s_wifi_color = dot_color;
            if (s_wifi_dot != NULL) {
                lv_obj_set_style_bg_color(s_wifi_dot, dot_color, 0);
            }
        }
        s_wifi_init = true;
    }

    /* ---- Storage ---- */
    if (s_storage_label != NULL) {
        const char *text;
        lv_color_t color = UI_COLOR_TEXT_SUB;
        if (st.sd_available) {
            text = "SD";
        } else if (st.storage_available) {
            text = "内置";
        } else {
            text = "无存储";
            color = UI_COLOR_DANGER;
        }
        if (!s_storage_init || strcmp(text, s_storage_text) != 0) {
            strlcpy(s_storage_text, text, sizeof(s_storage_text));
            lv_label_set_text(s_storage_label, s_storage_text);
        }
        if (!s_storage_init || !lv_color_eq(color, s_storage_color)) {
            s_storage_color = color;
            lv_obj_set_style_text_color(s_storage_label, color, 0);
        }
        s_storage_init = true;
    }

    /* ---- System telemetry (internal RAM free / CPU load / FPS, opt-in) ---- */
    if (s_sys_pill != NULL && s_sys_label != NULL) {
        pill_set_visible_cached(s_sys_pill, &s_sys_visible, s_show_telemetry);
        if (s_show_telemetry) {
            const int64_t now_ms = sys_time_ms();
            if (!s_sys_init || (now_ms - s_sys_last_ms) >= 1000) {
                s_sys_last_ms = now_ms;

                const size_t free_kb = heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024u;
                const uint32_t idle_pct = lv_timer_get_idle();
                const uint32_t cpu_pct = (idle_pct <= 100u) ? (100u - idle_pct) : 0u;
                uint32_t fps = 0;
#if CONFIG_ESP_LVGL_ADAPTER_ENABLE_FPS_STATS
                (void)esp_lv_adapter_get_fps(NULL, &fps);
#endif
                char text[32];
                snprintf(text, sizeof(text), "%uK · %u%% · %ufps",
                         (unsigned)free_kb, (unsigned)cpu_pct, (unsigned)fps);

                lv_color_t color = UI_COLOR_TEXT_SUB;
                if (free_kb < 20u) {
                    color = UI_COLOR_DANGER;
                } else if (free_kb < 35u) {
                    color = UI_COLOR_WARNING;
                }

                if (!s_sys_init || strcmp(text, s_sys_text) != 0) {
                    strlcpy(s_sys_text, text, sizeof(s_sys_text));
                    lv_label_set_text(s_sys_label, s_sys_text);
                }
                if (!s_sys_init || !lv_color_eq(color, s_sys_color)) {
                    s_sys_color = color;
                    lv_obj_set_style_text_color(s_sys_label, color, 0);
                }
                s_sys_init = true;
            }
        }
    }

    /* ---- Clock (HH:MM by default to avoid 1 Hz TRIPLE_FULL repaints) ---- */
    if (s_time_label != NULL) {
        if (!sys_time_synced() || st.now_ts <= 0) {
            if (s_clock_synced) {
                s_clock_synced = false;
                lv_label_set_text(s_time_label, UI_STATUS_TIME_UNSYNCED);
                lv_obj_set_style_text_color(s_time_label, UI_COLOR_TEXT_MUTED, 0);
            }
        } else {
            const time_t now = (time_t)st.now_ts;
            struct tm tm_local;
            if (localtime_r(&now, &tm_local) != NULL) {
                const bool need_update = !s_clock_synced ||
                                         tm_local.tm_min != s_last_min ||
                                         tm_local.tm_hour != s_last_hour ||
                                         (s_clock_seconds && tm_local.tm_sec != s_last_sec);
                if (need_update) {
                    if (s_clock_seconds) {
                        lv_label_set_text_fmt(s_time_label, "%02d:%02d:%02d",
                                              tm_local.tm_hour, tm_local.tm_min, tm_local.tm_sec);
                    } else {
                        lv_label_set_text_fmt(s_time_label, "%02d:%02d",
                                              tm_local.tm_hour, tm_local.tm_min);
                    }
                    s_last_sec = tm_local.tm_sec;
                    s_last_min = tm_local.tm_min;
                    s_last_hour = tm_local.tm_hour;
                    if (!s_clock_synced) {
                        s_clock_synced = true;
                        lv_obj_set_style_text_color(s_time_label, UI_COLOR_TEXT, 0);
                    }
                }
            } else if (s_clock_synced) {
                s_clock_synced = false;
                lv_label_set_text(s_time_label, UI_STATUS_TIME_UNSYNCED);
                lv_obj_set_style_text_color(s_time_label, UI_COLOR_TEXT_MUTED, 0);
            }
        }
    }

    /* ---- Weather pill ---- */
    if (s_weather_label != NULL) {
        char text[64];
        if (st.weather_valid) {
            if (st.weather_condition[0] != '\0') {
                snprintf(text, sizeof(text), "%s · %s %.0f°",
                         st.weather_city, st.weather_condition, (double)st.weather_temp);
            } else {
                snprintf(text, sizeof(text), "%s %.0f°",
                         st.weather_city, (double)st.weather_temp);
            }
        } else {
            text[0] = '\0';
        }
        const bool show = (text[0] != '\0');
        pill_set_visible_cached(s_weather_pill, &s_weather_visible, show);
        if (show && strcmp(text, s_weather_text) != 0) {
            strlcpy(s_weather_text, text, sizeof(s_weather_text));
            lv_label_set_text(s_weather_label, s_weather_text);
        }
    }

    /* ---- Sync pill ---- */
    if (s_sync_label != NULL) {
        char text[32];
        lv_color_t dot_color = UI_COLOR_TEXT_MUTED;
        if (st.syncing) {
            strlcpy(text, "同步中", sizeof(text));
            dot_color = UI_COLOR_ACCENT;
        } else if (st.todo_pending > 0) {
            snprintf(text, sizeof(text), "待同步 %ld", (long)st.todo_pending);
            dot_color = UI_COLOR_WARNING;
        } else if (st.todo_total > 0) {
            strlcpy(text, "已同步", sizeof(text));
            dot_color = UI_COLOR_SUCCESS;
        } else {
            text[0] = '\0';
        }
        const bool show = (text[0] != '\0');
        pill_set_visible_cached(s_sync_pill, &s_sync_visible, show);
        if (show) {
            if (strcmp(text, s_sync_text) != 0) {
                strlcpy(s_sync_text, text, sizeof(s_sync_text));
                lv_label_set_text(s_sync_label, s_sync_text);
            }
            if (!lv_color_eq(dot_color, s_sync_color)) {
                s_sync_color = dot_color;
                if (s_sync_dot != NULL) {
                    lv_obj_set_style_bg_color(s_sync_dot, dot_color, 0);
                }
            }
        }
    }

    ui_unlock();
    return ESP_OK;
}

void ui_statusbar_reload_config(void)
{
    s_show_telemetry = sys_config_get_bool_or(SYS_KEY_SHOW_TELEMETRY, false);
    s_clock_seconds = sys_config_get_bool_or(SYS_KEY_CLOCK_SECONDS, false);
    s_sys_init = false;
    s_last_sec = -1;
    s_last_min = -1;
    s_last_hour = -1;
    (void)ui_statusbar_refresh();
}
