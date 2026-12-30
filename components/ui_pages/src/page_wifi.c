/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file page_wifi.c
 * @brief Dark-gallery 2-column Bento WiFi workspace for 800x480 touchscreen.
 *
 * Layout (zero outer scroll, 772x408 usable canvas):
 *   - Header (44 px):
 *       [Back] "WiFi 网络"                        [重新扫描]
 *   - Main Bento Split (flex_grow=1, ~352 px tall):
 *       Left Status Card (272 px):
 *         Connection status pill + signal badge, current SSID, hairline
 *         divider, 4 dirty-checked KV rows (IP / signal / MAC / hostname),
 *         and bottom action buttons ([改回 DHCP] when static IP active,
 *         [断开连接]).
 *       Right AP List Card (flex_grow=1, ~488 px):
 *         Header with scan hint + AP count, and a windowed virtual AP list
 *         backed by PSRAM (s_aps[]) so scanning up to 24 APs never fragments
 *         internal RAM.
 *   - On-Demand Password Overlay (lv_layer_top()):
 *       Instantiated only when tapping an AP and destroyed on submit, cancel,
 *       or on_hide(), avoiding a permanently allocated on-screen keyboard.
 *
 * Rules preserved:
 *   - Scanning is always non-blocking (wifi_manager_start_scan).
 *   - Connect and static-IP reset write NVS in one-shot internal-RAM-stack
 *     background tasks so the LVGL thread never stalls on Flash writes.
 *   - Dynamic AP rows and overlay are released in on_hide() and rebuilt in
 *     on_show().
 */

#include "pages_internal.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "wifi_manager.h"

static const char *TAG = "page_wifi";

/* ------------------------------------------------------------------------ */
/* Scan list windowing constants                                             */
/* ------------------------------------------------------------------------ */

#define WIFI_ROW_HEIGHT      52
#define WIFI_ROW_GAP         6
#define WIFI_ROW_PITCH       (WIFI_ROW_HEIGHT + WIFI_ROW_GAP)
#define WIFI_WINDOW_BUFFER   1
#define WIFI_WINDOW_MAX_ROWS 10
#define WIFI_FALLBACK_VIEW_H 280

/* ------------------------------------------------------------------------ */
/* Page widgets & state                                                      */
/* ------------------------------------------------------------------------ */

static bool s_visible;

/* Left column: current connection card */
static lv_obj_t *s_status_dot;
static lv_obj_t *s_status_pill_label;
static lv_obj_t *s_rssi_badge;
static lv_obj_t *s_ssid_label;
static lv_obj_t *s_kv_ip;
static lv_obj_t *s_kv_rssi;
static lv_obj_t *s_kv_mac;
static lv_obj_t *s_kv_host;
static lv_obj_t *s_disc_btn;
static lv_obj_t *s_disc_btn_label;
static lv_obj_t *s_dhcp_btn;

/* Right column: scan list card */
static lv_obj_t *s_scan_status;
static lv_obj_t *s_scan_count_label;
static lv_obj_t *s_scan_list;
static lv_obj_t *s_scan_empty;
static lv_obj_t *s_gap_top;
static lv_obj_t *s_gap_bottom;
static int32_t s_gap_top_h = -1;
static int32_t s_gap_bottom_h = -1;
static int32_t s_view_h;
static int32_t s_row_h = WIFI_ROW_HEIGHT;

/* Windowed AP data (PSRAM) */
static EXT_RAM_BSS_ATTR wifi_ap_info_t s_aps[WIFI_MANAGER_MAX_APS];
static size_t s_ap_count;
static uint8_t s_slot_ap[WIFI_WINDOW_MAX_ROWS];

typedef struct {
    lv_obj_t *row;
    lv_obj_t *dot;
    lv_obj_t *name;
    lv_obj_t *meta;
} wifi_row_t;

static wifi_row_t s_rows[WIFI_WINDOW_MAX_ROWS];
static size_t s_row_count;
static size_t s_win_start;

/* Password overlay (created on demand on lv_layer_top()) */
static lv_obj_t *s_pass_overlay;
static lv_obj_t *s_pass_area;
static lv_obj_t *s_pass_eye_label;
static bool s_pass_revealed;
static char s_pending_ssid[WIFI_MANAGER_SSID_MAX + 1];

/* Dirty-check caches for left card */
static int s_cached_state = -1;
static bool s_cached_fixed;
static bool s_cached_fixed_valid;
static char s_cached_ssid[WIFI_MANAGER_SSID_MAX + 1];

/* Async worker guards */
static volatile bool s_connect_busy;
static volatile bool s_dhcp_busy;
static bool s_cached_can_reconnect;

/* Forward declarations */
static void refresh_status(void);
static void refresh_scan_hint(void);
static void render_scan_window(bool measure);
static void pass_overlay_open(const char *ssid);
static void pass_overlay_close(void);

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

static int32_t row_pitch(void)
{
    return (s_row_h > 0) ? (s_row_h + WIFI_ROW_GAP) : WIFI_ROW_PITCH;
}

static lv_color_t rssi_color(int8_t rssi)
{
    if (rssi >= -60) {
        return UI_COLOR_SUCCESS;
    }
    if (rssi >= -75) {
        return UI_COLOR_WARNING;
    }
    return UI_COLOR_TEXT_MUTED;
}

static const char *rssi_quality(int8_t rssi)
{
    if (rssi >= -55) {
        return "极佳";
    }
    if (rssi >= -68) {
        return "良好";
    }
    if (rssi >= -78) {
        return "一般";
    }
    return "较弱";
}

/* ------------------------------------------------------------------------ */
/* Async NVS / WiFi action workers (internal-RAM stack)                      */
/* ------------------------------------------------------------------------ */

typedef struct {
    char ssid[WIFI_MANAGER_SSID_MAX + 1];
    char password[WIFI_MANAGER_PASS_MAX + 1];
} wifi_connect_req_t;

typedef struct {
    esp_err_t err;
    char ssid[WIFI_MANAGER_SSID_MAX + 1];
} wifi_connect_res_t;

static void connect_done_async(void *arg)
{
    wifi_connect_res_t *res = (wifi_connect_res_t *)arg;
    if (res == NULL) {
        return;
    }
    if (res->err != ESP_OK) {
        ui_toast("连接启动失败：%s", esp_err_to_name(res->err));
    }
    if (s_visible) {
        refresh_status();
        refresh_scan_hint();
    }
    free(res);
}

static void wifi_connect_task(void *arg)
{
    wifi_connect_req_t *req = (wifi_connect_req_t *)arg;
    esp_err_t err = ESP_ERR_INVALID_ARG;
    char ssid_copy[WIFI_MANAGER_SSID_MAX + 1] = { 0 };

    if (req != NULL) {
        strlcpy(ssid_copy, req->ssid, sizeof(ssid_copy));
        err = wifi_manager_connect(req->ssid, req->password);
        memset(req->password, 0, sizeof(req->password));
        free(req);
    }

    s_connect_busy = false;

    wifi_connect_res_t *res = (wifi_connect_res_t *)malloc(sizeof(*res));
    if (res != NULL) {
        res->err = err;
        strlcpy(res->ssid, ssid_copy, sizeof(res->ssid));
        if (ui_run_async(connect_done_async, res) != ESP_OK) {
            free(res);
        }
    }
    vTaskDelete(NULL);
}

static void dhcp_done_async(void *arg)
{
    const esp_err_t err = (esp_err_t)(intptr_t)arg;
    if (err != ESP_OK) {
        ui_toast("改回 DHCP 失败：%s", esp_err_to_name(err));
    } else {
        ui_toast("已改回 DHCP，设备正在重新连接");
    }
    if (s_visible) {
        refresh_status();
    }
}

static void reconnect_done_async(void *arg)
{
    const esp_err_t err = (esp_err_t)(intptr_t)arg;
    if (err == ESP_ERR_NOT_FOUND) {
        ui_toast("没有已保存的网络，请从右侧列表选择");
    } else if (err != ESP_OK) {
        ui_toast("重连启动失败：%s", esp_err_to_name(err));
    } else {
        ui_toast("正在重新连接…");
    }
    if (s_visible) {
        refresh_status();
        refresh_scan_hint();
    }
}

static void wifi_reconnect_task(void *arg)
{
    (void)arg;
    const esp_err_t err = wifi_manager_reconnect();
    s_connect_busy = false;
    (void)ui_run_async(reconnect_done_async, (void *)(intptr_t)err);
    vTaskDelete(NULL);
}

static void wifi_dhcp_task(void *arg)
{
    (void)arg;
    const esp_err_t err = wifi_manager_set_static_ip("");
    s_dhcp_busy = false;
    (void)ui_run_async(dhcp_done_async, (void *)(intptr_t)err);
    vTaskDelete(NULL);
}

/* ------------------------------------------------------------------------ */
/* Scan list windowing                                                       */
/* ------------------------------------------------------------------------ */

static void ap_clicked_cb(lv_event_t *e)
{
    const size_t slot = (size_t)(uintptr_t)lv_event_get_user_data(e);
    if (slot >= s_row_count || slot >= WIFI_WINDOW_MAX_ROWS) {
        return;
    }
    const size_t ap_idx = s_slot_ap[slot];
    if (ap_idx >= s_ap_count) {
        return;
    }

    const char *ssid = s_aps[ap_idx].ssid[0] ? s_aps[ap_idx].ssid : "(隐藏网络)";
    pass_overlay_open(ssid);
}

static void scan_clicked_cb(lv_event_t *e)
{
    (void)e;
    const esp_err_t err = wifi_manager_start_scan();
    if (err == ESP_OK) {
        label_set_if_diff(s_scan_status, "正在扫描附近网络…");
    } else {
        ui_toast("扫描失败：%s", esp_err_to_name(err));
    }
}

static lv_obj_t *gap_create(void)
{
    lv_obj_t *gap = lv_obj_create(s_scan_list);
    if (gap == NULL) {
        return NULL;
    }
    lv_obj_remove_style_all(gap);
    lv_obj_set_width(gap, LV_PCT(100));
    lv_obj_set_height(gap, 0);
    lv_obj_remove_flag(gap, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(gap, LV_OBJ_FLAG_HIDDEN);
    return gap;
}

static void window_gaps(size_t start, size_t slots, size_t total)
{
    if (s_gap_top == NULL || s_gap_bottom == NULL) {
        return;
    }

    if (slots == 0 || total == 0) {
        if (!lv_obj_has_flag(s_gap_top, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_add_flag(s_gap_top, LV_OBJ_FLAG_HIDDEN);
        }
        if (!lv_obj_has_flag(s_gap_bottom, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_add_flag(s_gap_bottom, LV_OBJ_FLAG_HIDDEN);
        }
        s_gap_top_h = -1;
        s_gap_bottom_h = -1;
        return;
    }

    if (start > 0) {
        const int32_t h = (int32_t)(start * (size_t)row_pitch()) - WIFI_ROW_GAP;
        if (lv_obj_has_flag(s_gap_top, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_remove_flag(s_gap_top, LV_OBJ_FLAG_HIDDEN);
        }
        if (h != s_gap_top_h) {
            s_gap_top_h = h;
            lv_obj_set_height(s_gap_top, h);
        }
    } else {
        if (!lv_obj_has_flag(s_gap_top, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_add_flag(s_gap_top, LV_OBJ_FLAG_HIDDEN);
        }
        s_gap_top_h = -1;
    }

    const size_t rest = (start + slots < total) ? (total - start - slots) : 0;
    if (rest > 0) {
        const int32_t h = (int32_t)(rest * (size_t)row_pitch()) - WIFI_ROW_GAP;
        if (lv_obj_has_flag(s_gap_bottom, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_remove_flag(s_gap_bottom, LV_OBJ_FLAG_HIDDEN);
        }
        if (h != s_gap_bottom_h) {
            s_gap_bottom_h = h;
            lv_obj_set_height(s_gap_bottom, h);
        }
    } else {
        if (!lv_obj_has_flag(s_gap_bottom, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_add_flag(s_gap_bottom, LV_OBJ_FLAG_HIDDEN);
        }
        s_gap_bottom_h = -1;
    }
}

static void window_paint(size_t start, size_t slots)
{
    wifi_mgr_state_t state = WIFI_MGR_DISCONNECTED;
    (void)wifi_manager_get_state(&state);
    char cur_ssid[WIFI_MANAGER_SSID_MAX + 1] = { 0 };
    if (state == WIFI_MGR_CONNECTED) {
        (void)wifi_manager_get_ssid(cur_ssid, sizeof(cur_ssid));
    }

    for (size_t i = 0; i < slots; i++) {
        const size_t idx = start + i;
        if (idx >= s_ap_count || i >= WIFI_WINDOW_MAX_ROWS) {
            break;
        }
        wifi_row_t *r = &s_rows[i];
        if (r->name == NULL || r->meta == NULL) {
            break;
        }

        s_slot_ap[i] = (uint8_t)idx;

        const char *ssid = s_aps[idx].ssid[0] ? s_aps[idx].ssid : "(隐藏网络)";
        const bool is_cur = (cur_ssid[0] != '\0' && strcmp(cur_ssid, ssid) == 0);

        label_set_if_diff(r->name, ssid);
        lv_obj_set_style_text_color(r->name, is_cur ? UI_COLOR_SUCCESS : UI_COLOR_TEXT, 0);

        if (r->dot != NULL) {
            lv_obj_set_style_bg_color(r->dot,
                                      is_cur ? UI_COLOR_SUCCESS : rssi_color(s_aps[idx].rssi),
                                      0);
        }

        char meta[64];
        if (is_cur) {
            snprintf(meta, sizeof(meta), "已连接 · %d dBm · ch%u",
                     (int)s_aps[idx].rssi, (unsigned)s_aps[idx].channel);
        } else {
            snprintf(meta, sizeof(meta), "%d dBm · ch%u · %s",
                     (int)s_aps[idx].rssi, (unsigned)s_aps[idx].channel,
                     s_aps[idx].authmode == WIFI_AUTH_OPEN ? "开放" : "加密");
        }
        label_set_if_diff(r->meta, meta);
        lv_obj_set_style_text_color(r->meta, is_cur ? UI_COLOR_SUCCESS : UI_COLOR_TEXT_MUTED, 0);
    }
}

static bool row_create(size_t slot)
{
    wifi_row_t *r = &s_rows[slot];

    lv_obj_t *row = lv_button_create(s_scan_list);
    if (row == NULL) {
        return false;
    }
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, WIFI_ROW_HEIGHT);
    lv_obj_set_style_bg_color(row, UI_COLOR_PILL_BG, 0);
    lv_obj_set_style_bg_color(row, UI_COLOR_SURFACE_ALT, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(row, 1, 0);
    lv_obj_set_style_border_color(row, UI_COLOR_BORDER, 0);
    lv_obj_set_style_border_color(row, UI_COLOR_BORDER_STRONG, LV_STATE_PRESSED);
    lv_obj_set_style_border_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(row, 12, 0);
    lv_obj_set_style_shadow_width(row, 0, 0);
    lv_obj_set_style_pad_hor(row, 14, 0);
    lv_obj_set_style_pad_column(row, 10, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);

    lv_obj_t *dot = lv_obj_create(row);
    if (dot == NULL) {
        lv_obj_delete(row);
        return false;
    }
    lv_obj_remove_style_all(dot);
    lv_obj_set_size(dot, 7, 7);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(dot, UI_COLOR_TEXT_MUTED, 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);

    lv_obj_t *name = lv_label_create(row);
    if (name == NULL) {
        lv_obj_delete(row);
        return false;
    }
    lv_obj_set_flex_grow(name, 1);
    lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(name, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(name, UI_COLOR_TEXT, 0);

    lv_obj_t *meta = lv_label_create(row);
    if (meta == NULL) {
        lv_obj_delete(row);
        return false;
    }
    lv_obj_set_style_text_font(meta, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(meta, UI_COLOR_TEXT_MUTED, 0);

    lv_obj_t *chev = lv_label_create(row);
    if (chev != NULL) {
        lv_label_set_text(chev, LV_SYMBOL_RIGHT);
        lv_obj_set_style_text_font(chev, ui_font(UI_FONT_SMALL), 0);
        lv_obj_set_style_text_color(chev, UI_COLOR_CHEVRON, 0);
    }

    lv_obj_add_event_cb(row, ap_clicked_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)slot);

    r->row = row;
    r->dot = dot;
    r->name = name;
    r->meta = meta;
    return true;
}

static void rows_clear(void)
{
    for (size_t i = 0; i < s_row_count; i++) {
        if (s_rows[i].row != NULL) {
            lv_obj_delete(s_rows[i].row);
            s_rows[i].row = NULL;
        }
        s_rows[i].dot = NULL;
        s_rows[i].name = NULL;
        s_rows[i].meta = NULL;
    }
    s_row_count = 0;
    s_win_start = 0;
}

static void scan_empty_show(void)
{
    if (s_scan_list == NULL || s_scan_empty != NULL) {
        return;
    }
    s_scan_empty = lv_label_create(s_scan_list);
    if (s_scan_empty == NULL) {
        return;
    }
    lv_label_set_text(s_scan_empty, "还没有扫描结果，点击右上角「重新扫描」。");
    lv_obj_set_width(s_scan_empty, LV_PCT(100));
    lv_label_set_long_mode(s_scan_empty, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(s_scan_empty, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(s_scan_empty, UI_COLOR_TEXT_MUTED, 0);
    lv_obj_set_style_pad_top(s_scan_empty, 24, 0);
    lv_obj_set_style_text_align(s_scan_empty, LV_TEXT_ALIGN_CENTER, 0);
}

static void scan_empty_hide(void)
{
    if (s_scan_empty != NULL) {
        lv_obj_delete(s_scan_empty);
        s_scan_empty = NULL;
    }
}

static void update_scan_count(void)
{
    if (s_scan_count_label == NULL) {
        return;
    }
    char buf[24];
    snprintf(buf, sizeof(buf), "%u 个网络", (unsigned)s_ap_count);
    label_set_if_diff(s_scan_count_label, buf);
}

static void render_scan_window(bool measure)
{
    if (s_scan_list == NULL) {
        return;
    }

    update_scan_count();
    const size_t total = s_ap_count;

    if (total == 0) {
        if (s_row_count != 0) {
            rows_clear();
        }
        window_gaps(0, 0, 0);
        scan_empty_show();
        return;
    }

    scan_empty_hide();

    if (measure) {
        lv_obj_update_layout(s_scan_list);
        const int32_t h = lv_obj_get_height(s_scan_list);
        if (h > 0) {
            s_view_h = h;
        }
        if (s_row_count > 0 && s_rows[0].row != NULL) {
            const int32_t rh = lv_obj_get_height(s_rows[0].row);
            if (rh > 0) {
                s_row_h = rh;
            }
        }
    }
    if (s_view_h <= 0) {
        s_view_h = WIFI_FALLBACK_VIEW_H;
    }

    const size_t visible = (size_t)((s_view_h + row_pitch() - 1) / row_pitch());
    size_t win = visible + 2 * WIFI_WINDOW_BUFFER;
    if (win > WIFI_WINDOW_MAX_ROWS) {
        win = WIFI_WINDOW_MAX_ROWS;
    }
    if (win < visible) {
        win = visible;
    }
    const size_t slots = (win < total) ? win : total;

    size_t first = 0;
    const int32_t scroll_y = lv_obj_get_scroll_y(s_scan_list);
    if (scroll_y > 0) {
        first = (size_t)(scroll_y / row_pitch());
    }
    size_t start = (first > WIFI_WINDOW_BUFFER) ? first - WIFI_WINDOW_BUFFER : 0;
    if (start + slots > total) {
        start = total - slots;
    }

    if (measure) {
        if (slots != s_row_count) {
            window_gaps(start, slots, total);
            rows_clear();
            for (size_t i = 0; i < slots; i++) {
                if (!row_create(i)) {
                    SYS_LOGE(TAG, "scan list out of memory");
                    break;
                }
                s_row_count++;
            }
            if (s_gap_bottom != NULL) {
                lv_obj_move_to_index(s_gap_bottom, -1);
            }
            SYS_LOGD(TAG, "scan list: %u aps, %u rows in window",
                     (unsigned)total, (unsigned)s_row_count);
        }
    } else {
        if (s_row_count == 0) {
            return;
        }
        if (start + s_row_count > total) {
            start = total - s_row_count;
        }
        if (start == s_win_start) {
            return;
        }
    }

    s_win_start = start;
    window_gaps(start, s_row_count, total);
    window_paint(start, s_row_count);
}

static void scan_list_scroll_cb(lv_event_t *e)
{
    (void)e;
    render_scan_window(false);
}

static void reload_scan_cache(void)
{
    size_t count = 0;
    if (wifi_manager_get_scan_result(s_aps, WIFI_MANAGER_MAX_APS, &count) != ESP_OK ||
        count == 0) {
        s_ap_count = 0;
        return;
    }
    s_ap_count = (count > WIFI_MANAGER_MAX_APS) ? WIFI_MANAGER_MAX_APS : count;
}

/* ------------------------------------------------------------------------ */
/* On-demand password overlay (lv_layer_top())                               */
/* ------------------------------------------------------------------------ */

static void pass_overlay_close(void)
{
    if (s_pass_overlay != NULL) {
        lv_obj_t *ov = s_pass_overlay;
        s_pass_overlay = NULL;
        s_pass_area = NULL;
        s_pass_eye_label = NULL;
        s_pass_revealed = false;
        lv_obj_add_flag(ov, LV_OBJ_FLAG_HIDDEN);
        lv_obj_delete_async(ov);
    }
}

static void pass_submit(void)
{
    if (s_connect_busy) {
        ui_toast("正在启动连接，请稍候");
        return;
    }
    const char *password = (s_pass_area != NULL) ? lv_textarea_get_text(s_pass_area) : "";

    wifi_connect_req_t *req = (wifi_connect_req_t *)malloc(sizeof(*req));
    if (req == NULL) {
        ui_toast("内存不足，无法连接");
        return;
    }
    strlcpy(req->ssid, s_pending_ssid, sizeof(req->ssid));
    strlcpy(req->password, password ? password : "", sizeof(req->password));

    pass_overlay_close();

    s_connect_busy = true;
    if (xTaskCreate(wifi_connect_task, "wifi_conn", 4096, req, 4, NULL) != pdPASS) {
        s_connect_busy = false;
        memset(req->password, 0, sizeof(req->password));
        free(req);
        ui_toast("连接任务启动失败");
        return;
    }
    ui_toast("正在连接 %s", s_pending_ssid);
}

static void pass_connect_cb(lv_event_t *e)
{
    (void)e;
    pass_submit();
}

static void pass_cancel_cb(lv_event_t *e)
{
    (void)e;
    pass_overlay_close();
}

static void pass_eye_toggle_cb(lv_event_t *e)
{
    (void)e;
    if (s_pass_area == NULL) {
        return;
    }
    s_pass_revealed = !s_pass_revealed;
    lv_textarea_set_password_mode(s_pass_area, !s_pass_revealed);
    label_set_if_diff(s_pass_eye_label, s_pass_revealed ? "隐藏" : "显示");
}

static void pass_kb_event_cb(lv_event_t *e)
{
    const lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_READY) {
        pass_submit();
    } else if (code == LV_EVENT_CANCEL) {
        pass_overlay_close();
    }
}

static void pass_overlay_open(const char *ssid)
{
    if (ssid == NULL || ssid[0] == '\0') {
        return;
    }
    pass_overlay_close();
    strlcpy(s_pending_ssid, ssid, sizeof(s_pending_ssid));
    s_pass_revealed = false;

    s_pass_overlay = lv_obj_create(lv_layer_top());
    if (s_pass_overlay == NULL) {
        return;
    }
    lv_obj_remove_style_all(s_pass_overlay);
    lv_obj_set_size(s_pass_overlay, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_pass_overlay, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_pass_overlay, LV_OPA_70, 0);
    lv_obj_set_flex_flow(s_pass_overlay, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_pass_overlay, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(s_pass_overlay, 10, 0);
    lv_obj_set_style_pad_row(s_pass_overlay, 8, 0);
    lv_obj_remove_flag(s_pass_overlay, LV_OBJ_FLAG_SCROLLABLE);

    /* Dialog bar above keyboard */
    lv_obj_t *panel = lv_obj_create(s_pass_overlay);
    lv_obj_remove_style_all(panel);
    lv_obj_set_width(panel, LV_PCT(100));
    lv_obj_set_height(panel, LV_SIZE_CONTENT);
    page_style_surface(panel, UI_CARD_RADIUS);
    lv_obj_set_style_pad_all(panel, 12, 0);
    lv_obj_set_style_pad_row(panel, 8, 0);
    lv_obj_set_flex_flow(panel, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *top = lv_obj_create(panel);
    lv_obj_remove_style_all(top);
    lv_obj_set_width(top, LV_PCT(100));
    lv_obj_set_height(top, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(top, 8, 0);
    lv_obj_remove_flag(top, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(top);
    lv_label_set_text_fmt(title, "连接到 %s", s_pending_ssid);
    lv_obj_set_flex_grow(title, 1);
    lv_label_set_long_mode(title, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(title, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(title, UI_COLOR_TEXT, 0);

    lv_obj_t *eye = lv_button_create(top);
    lv_obj_set_height(eye, 30);
    lv_obj_set_style_pad_hor(eye, 12, 0);
    s_pass_eye_label = lv_label_create(eye);
    lv_label_set_text(s_pass_eye_label, "显示");
    lv_obj_set_style_text_font(s_pass_eye_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_center(s_pass_eye_label);
    page_style_button(eye, UI_COLOR_SURFACE_ALT, UI_COLOR_TEXT_SUB, true);
    lv_obj_add_event_cb(eye, pass_eye_toggle_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *row = lv_obj_create(panel);
    lv_obj_remove_style_all(row);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 8, 0);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    s_pass_area = lv_textarea_create(row);
    lv_textarea_set_one_line(s_pass_area, true);
    lv_textarea_set_password_mode(s_pass_area, true);
    lv_textarea_set_max_length(s_pass_area, WIFI_MANAGER_PASS_MAX);
    lv_textarea_set_placeholder_text(s_pass_area, "输入密码（开放网络可留空）");
    lv_obj_set_flex_grow(s_pass_area, 1);
    lv_obj_set_style_text_font(s_pass_area, ui_font(UI_FONT_BODY), 0);
    page_style_textarea(s_pass_area);

    lv_obj_t *ok = lv_button_create(row);
    lv_obj_set_height(ok, UI_TOUCH_MIN);
    lv_obj_set_style_pad_hor(ok, 20, 0);
    lv_obj_t *ok_label = lv_label_create(ok);
    lv_label_set_text(ok_label, "连接");
    lv_obj_set_style_text_font(ok_label, ui_font(UI_FONT_BODY), 0);
    lv_obj_center(ok_label);
    page_style_button(ok, UI_COLOR_PRIMARY, UI_COLOR_ON_PRIMARY, true);
    lv_obj_add_event_cb(ok, pass_connect_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *cancel = lv_button_create(row);
    lv_obj_set_height(cancel, UI_TOUCH_MIN);
    lv_obj_set_style_pad_hor(cancel, 16, 0);
    lv_obj_t *cancel_label = lv_label_create(cancel);
    lv_label_set_text(cancel_label, "取消");
    lv_obj_set_style_text_font(cancel_label, ui_font(UI_FONT_BODY), 0);
    lv_obj_center(cancel_label);
    page_style_button(cancel, UI_COLOR_SURFACE_ALT, UI_COLOR_TEXT, true);
    lv_obj_add_event_cb(cancel, pass_cancel_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *kb = ui_keyboard_create(s_pass_overlay, s_pass_area);
    if (kb != NULL) {
        lv_obj_add_event_cb(kb, pass_kb_event_cb, LV_EVENT_ALL, NULL);
    }
}

/* ------------------------------------------------------------------------ */
/* Left card actions                                                         */
/* ------------------------------------------------------------------------ */

static void disconnect_clicked_cb(lv_event_t *e)
{
    (void)e;
    wifi_mgr_state_t state = WIFI_MGR_DISCONNECTED;
    (void)wifi_manager_get_state(&state);

    if (state == WIFI_MGR_CONNECTED || state == WIFI_MGR_CONNECTING) {
        if (wifi_manager_disconnect() == ESP_OK) {
            ui_toast("已断开连接");
            refresh_status();
            refresh_scan_hint();
        }
        return;
    }

    if (s_connect_busy) {
        ui_toast("正在启动连接，请稍候");
        return;
    }
    s_connect_busy = true;
    if (xTaskCreate(wifi_reconnect_task, "wifi_reconn", 4096, NULL, 4, NULL) != pdPASS) {
        s_connect_busy = false;
        ui_toast("重连任务启动失败");
    }
}

static void dhcp_clicked_cb(lv_event_t *e)
{
    (void)e;
    if (s_dhcp_busy) {
        return;
    }
    s_dhcp_busy = true;
    if (xTaskCreate(wifi_dhcp_task, "wifi_dhcp", 3072, NULL, 4, NULL) != pdPASS) {
        s_dhcp_busy = false;
        ui_toast("改回 DHCP 启动失败");
    }
}

/* ------------------------------------------------------------------------ */
/* Status & hint refresh (dirty-checked)                                     */
/* ------------------------------------------------------------------------ */

static void refresh_status(void)
{
    if (s_ssid_label == NULL) {
        return;
    }

    wifi_mgr_state_t state = WIFI_MGR_DISCONNECTED;
    (void)wifi_manager_get_state(&state);
    const bool connected = (state == WIFI_MGR_CONNECTED);
    const bool fixed = (wifi_manager_get_static_ip()[0] != '\0');

    char ip[16] = { 0 };
    char mac[18] = { 0 };
    char ssid[WIFI_MANAGER_SSID_MAX + 1] = { 0 };
    (void)wifi_manager_get_ip(ip, sizeof(ip));
    (void)wifi_manager_get_mac(mac, sizeof(mac));
    (void)wifi_manager_get_ssid(ssid, sizeof(ssid));
    const int8_t rssi = wifi_manager_get_rssi();

    const bool can_reconnect = (ssid[0] != '\0');

    if ((int)state != s_cached_state || can_reconnect != s_cached_can_reconnect) {
        s_cached_state = (int)state;
        s_cached_can_reconnect = can_reconnect;
        lv_color_t dot_c = UI_COLOR_TEXT_MUTED;
        if (state == WIFI_MGR_CONNECTED) {
            dot_c = UI_COLOR_SUCCESS;
        } else if (state == WIFI_MGR_CONNECTING) {
            dot_c = UI_COLOR_WARNING;
        } else if (state == WIFI_MGR_FAILED) {
            dot_c = UI_COLOR_DANGER;
        }
        if (s_status_dot != NULL) {
            lv_obj_set_style_bg_color(s_status_dot, dot_c, 0);
        }
        label_set_if_diff(s_status_pill_label, wifi_manager_state_name(state));
        if (s_status_pill_label != NULL) {
            lv_obj_set_style_text_color(s_status_pill_label,
                                        connected ? UI_COLOR_SUCCESS : UI_COLOR_TEXT_SUB, 0);
        }
        if (s_disc_btn != NULL) {
            if (connected || state == WIFI_MGR_CONNECTING) {
                label_set_if_diff(s_disc_btn_label, "断开连接");
                page_style_button(s_disc_btn, UI_COLOR_DANGER, UI_COLOR_DANGER, true);
                lv_obj_remove_state(s_disc_btn, LV_STATE_DISABLED);
                lv_obj_set_style_opa(s_disc_btn, LV_OPA_COVER, 0);
            } else if (can_reconnect) {
                label_set_if_diff(s_disc_btn_label, "立即重连");
                page_style_button(s_disc_btn, UI_COLOR_PRIMARY, UI_COLOR_ON_PRIMARY, true);
                lv_obj_remove_state(s_disc_btn, LV_STATE_DISABLED);
                lv_obj_set_style_opa(s_disc_btn, LV_OPA_COVER, 0);
            } else {
                label_set_if_diff(s_disc_btn_label, "断开连接");
                page_style_button(s_disc_btn, UI_COLOR_DANGER, UI_COLOR_DANGER, true);
                lv_obj_add_state(s_disc_btn, LV_STATE_DISABLED);
                lv_obj_set_style_opa(s_disc_btn, LV_OPA_40, 0);
            }
        }
    }

    if (!s_cached_fixed_valid || fixed != s_cached_fixed) {
        s_cached_fixed = fixed;
        s_cached_fixed_valid = true;
        if (s_dhcp_btn != NULL) {
            if (fixed) {
                lv_obj_remove_flag(s_dhcp_btn, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(s_dhcp_btn, LV_OBJ_FLAG_HIDDEN);
            }
        }
    }

    label_set_if_diff(s_ssid_label, ssid[0] ? ssid : "未连接网络");
    if (strcmp(s_cached_ssid, ssid) != 0) {
        strlcpy(s_cached_ssid, ssid, sizeof(s_cached_ssid));
        if (s_row_count > 0) {
            window_paint(s_win_start, s_row_count);
        }
    }

    char buf[40];
    if (connected && rssi != 0) {
        snprintf(buf, sizeof(buf), "%d dBm", (int)rssi);
        label_set_if_diff(s_rssi_badge, buf);
        lv_obj_set_style_text_color(s_rssi_badge, rssi_color(rssi), 0);

        snprintf(buf, sizeof(buf), "%d dBm · %s", (int)rssi, rssi_quality(rssi));
        label_set_if_diff(s_kv_rssi, buf);
    } else {
        label_set_if_diff(s_rssi_badge, "-- dBm");
        lv_obj_set_style_text_color(s_rssi_badge, UI_COLOR_TEXT_MUTED, 0);
        label_set_if_diff(s_kv_rssi, "--");
    }

    if (ip[0] != '\0' && strcmp(ip, "0.0.0.0") != 0) {
        snprintf(buf, sizeof(buf), "%s%s", ip, fixed ? " (固定)" : "");
        label_set_if_diff(s_kv_ip, buf);
    } else {
        label_set_if_diff(s_kv_ip, "未分配");
    }

    label_set_if_diff(s_kv_mac, mac[0] ? mac : "--");
    snprintf(buf, sizeof(buf), "%s.local", WIFI_MANAGER_HOSTNAME);
    label_set_if_diff(s_kv_host, buf);
}

static void refresh_scan_hint(void)
{
    if (s_scan_status == NULL) {
        return;
    }

    wifi_mgr_state_t state = WIFI_MGR_DISCONNECTED;
    (void)wifi_manager_get_state(&state);

    if (state == WIFI_MGR_CONNECTED) {
        label_set_if_diff(s_scan_status, "附近网络 · 点击可切换");
    } else if (state == WIFI_MGR_CONNECTING) {
        label_set_if_diff(s_scan_status, "正在连接网络…");
    } else if (state == WIFI_MGR_FAILED) {
        label_set_if_diff(s_scan_status, "重连中 · 可点左侧立即重连或重选网络");
    } else {
        label_set_if_diff(s_scan_status, "附近网络 · 点击连接");
    }
}

/* ------------------------------------------------------------------------ */
/* Layout builders                                                           */
/* ------------------------------------------------------------------------ */

static lv_obj_t *kv_row_create(lv_obj_t *parent, const char *key)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 8, 0);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *k = lv_label_create(row);
    lv_label_set_text(k, key);
    lv_obj_set_style_text_font(k, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(k, UI_COLOR_TEXT_MUTED, 0);

    lv_obj_t *v = lv_label_create(row);
    lv_label_set_text(v, "--");
    lv_obj_set_flex_grow(v, 1);
    lv_label_set_long_mode(v, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_font(v, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(v, UI_COLOR_TEXT, 0);
    return v;
}

static esp_err_t build_left_card(lv_obj_t *split)
{
    lv_obj_t *card = lv_obj_create(split);
    if (card == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(card);
    lv_obj_set_width(card, 272);
    lv_obj_set_height(card, LV_PCT(100));
    page_style_surface(card, UI_CARD_RADIUS);
    lv_obj_set_style_pad_all(card, 16, 0);
    lv_obj_set_style_pad_row(card, 10, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    /* Top row: status pill + RSSI badge */
    lv_obj_t *top = lv_obj_create(card);
    lv_obj_remove_style_all(top);
    lv_obj_set_width(top, LV_PCT(100));
    lv_obj_set_height(top, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(top, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *pill = lv_obj_create(top);
    lv_obj_remove_style_all(pill);
    lv_obj_set_size(pill, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(pill, UI_COLOR_PILL_BG, 0);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(pill, 1, 0);
    lv_obj_set_style_border_color(pill, UI_COLOR_BORDER, 0);
    lv_obj_set_style_border_opa(pill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(pill, 10, 0);
    lv_obj_set_style_pad_ver(pill, 4, 0);
    lv_obj_set_style_pad_column(pill, 6, 0);
    lv_obj_set_flex_flow(pill, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(pill, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(pill, LV_OBJ_FLAG_SCROLLABLE);

    s_status_dot = lv_obj_create(pill);
    lv_obj_remove_style_all(s_status_dot);
    lv_obj_set_size(s_status_dot, 7, 7);
    lv_obj_set_style_radius(s_status_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_status_dot, UI_COLOR_TEXT_MUTED, 0);
    lv_obj_set_style_bg_opa(s_status_dot, LV_OPA_COVER, 0);

    s_status_pill_label = lv_label_create(pill);
    lv_label_set_text(s_status_pill_label, "未连接");
    lv_obj_set_style_text_font(s_status_pill_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_status_pill_label, UI_COLOR_TEXT_SUB, 0);

    s_rssi_badge = lv_label_create(top);
    lv_label_set_text(s_rssi_badge, "-- dBm");
    lv_obj_set_style_text_font(s_rssi_badge, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_rssi_badge, UI_COLOR_TEXT_MUTED, 0);

    /* SSID headline */
    s_ssid_label = lv_label_create(card);
    lv_obj_set_width(s_ssid_label, LV_PCT(100));
    lv_label_set_long_mode(s_ssid_label, LV_LABEL_LONG_MODE_DOTS);
    lv_label_set_text(s_ssid_label, "未连接网络");
    lv_obj_set_style_text_font(s_ssid_label, ui_font(UI_FONT_TITLE), 0);
    lv_obj_set_style_text_color(s_ssid_label, UI_COLOR_TEXT, 0);

    /* Hairline divider */
    lv_obj_t *div = lv_obj_create(card);
    lv_obj_remove_style_all(div);
    lv_obj_set_width(div, LV_PCT(100));
    lv_obj_set_height(div, 1);
    lv_obj_set_style_bg_color(div, UI_COLOR_BORDER, 0);
    lv_obj_set_style_bg_opa(div, LV_OPA_COVER, 0);

    /* KV block (grows to push action buttons to bottom) */
    lv_obj_t *kv = lv_obj_create(card);
    lv_obj_remove_style_all(kv);
    lv_obj_set_width(kv, LV_PCT(100));
    lv_obj_set_flex_grow(kv, 1);
    lv_obj_set_flex_flow(kv, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(kv, 9, 0);
    lv_obj_set_style_pad_top(kv, 2, 0);
    lv_obj_remove_flag(kv, LV_OBJ_FLAG_SCROLLABLE);

    s_kv_ip   = kv_row_create(kv, "IP 地址");
    s_kv_rssi = kv_row_create(kv, "信号强度");
    s_kv_mac  = kv_row_create(kv, "MAC");
    s_kv_host = kv_row_create(kv, "主机名");

    /* Bottom action stack */
    lv_obj_t *actions = lv_obj_create(card);
    lv_obj_remove_style_all(actions);
    lv_obj_set_width(actions, LV_PCT(100));
    lv_obj_set_height(actions, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(actions, 8, 0);
    lv_obj_remove_flag(actions, LV_OBJ_FLAG_SCROLLABLE);

    s_dhcp_btn = lv_button_create(actions);
    lv_obj_set_width(s_dhcp_btn, LV_PCT(100));
    lv_obj_set_height(s_dhcp_btn, 36);
    lv_obj_t *dhcp_lbl = lv_label_create(s_dhcp_btn);
    lv_label_set_text(dhcp_lbl, "改回 DHCP");
    lv_obj_set_style_text_font(dhcp_lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_center(dhcp_lbl);
    page_style_button(s_dhcp_btn, UI_COLOR_SURFACE_ALT, UI_COLOR_TEXT, true);
    lv_obj_add_event_cb(s_dhcp_btn, dhcp_clicked_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_flag(s_dhcp_btn, LV_OBJ_FLAG_HIDDEN);

    s_disc_btn = lv_button_create(actions);
    lv_obj_set_width(s_disc_btn, LV_PCT(100));
    lv_obj_set_height(s_disc_btn, 40);
    s_disc_btn_label = lv_label_create(s_disc_btn);
    lv_label_set_text(s_disc_btn_label, "断开连接");
    lv_obj_set_style_text_font(s_disc_btn_label, ui_font(UI_FONT_BODY), 0);
    lv_obj_center(s_disc_btn_label);
    page_style_button(s_disc_btn, UI_COLOR_DANGER, UI_COLOR_DANGER, true);
    lv_obj_add_event_cb(s_disc_btn, disconnect_clicked_cb, LV_EVENT_CLICKED, NULL);

    return ESP_OK;
}

static esp_err_t build_right_card(lv_obj_t *split)
{
    lv_obj_t *card = lv_obj_create(split);
    if (card == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(card);
    lv_obj_set_flex_grow(card, 1);
    lv_obj_set_height(card, LV_PCT(100));
    page_style_surface(card, UI_CARD_RADIUS);
    lv_obj_set_style_pad_all(card, 14, 0);
    lv_obj_set_style_pad_row(card, 10, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    /* Card header */
    lv_obj_t *hdr = lv_obj_create(card);
    lv_obj_remove_style_all(hdr);
    lv_obj_set_width(hdr, LV_PCT(100));
    lv_obj_set_height(hdr, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(hdr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(hdr, 8, 0);
    lv_obj_remove_flag(hdr, LV_OBJ_FLAG_SCROLLABLE);

    s_scan_status = lv_label_create(hdr);
    lv_obj_set_flex_grow(s_scan_status, 1);
    lv_label_set_long_mode(s_scan_status, LV_LABEL_LONG_MODE_DOTS);
    lv_label_set_text(s_scan_status, "附近网络 · 点击连接");
    lv_obj_set_style_text_font(s_scan_status, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_scan_status, UI_COLOR_TEXT_SUB, 0);

    s_scan_count_label = lv_label_create(hdr);
    lv_label_set_text(s_scan_count_label, "0 个网络");
    lv_obj_set_style_text_font(s_scan_count_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_scan_count_label, UI_COLOR_TEXT_MUTED, 0);

    /* Windowed scrollable AP list */
    s_scan_list = lv_obj_create(card);
    lv_obj_remove_style_all(s_scan_list);
    lv_obj_set_width(s_scan_list, LV_PCT(100));
    lv_obj_set_flex_grow(s_scan_list, 1);
    lv_obj_set_flex_flow(s_scan_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_scan_list, WIFI_ROW_GAP, 0);
    lv_obj_set_style_pad_right(s_scan_list, 4, 0);
    lv_obj_add_flag(s_scan_list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_scan_list, LV_DIR_VER);

    s_gap_top = gap_create();
    s_gap_bottom = gap_create();
    if (s_gap_top == NULL || s_gap_bottom == NULL) {
        return ESP_ERR_NO_MEM;
    }

    lv_obj_add_event_cb(s_scan_list, scan_list_scroll_cb, LV_EVENT_SCROLL, NULL);
    return ESP_OK;
}

/* ------------------------------------------------------------------------ */
/* Page lifecycle                                                            */
/* ------------------------------------------------------------------------ */

static esp_err_t wifi_create(lv_obj_t *parent)
{
    lv_obj_t *header = page_header_create(parent, "WiFi 网络");
    if (header != NULL) {
        lv_obj_t *scan_btn = lv_button_create(header);
        lv_obj_set_height(scan_btn, 36);
        lv_obj_set_style_pad_hor(scan_btn, 16, 0);
        lv_obj_t *scan_lbl = lv_label_create(scan_btn);
        lv_label_set_text(scan_lbl, LV_SYMBOL_REFRESH "  重新扫描");
        lv_obj_set_style_text_font(scan_lbl, ui_font(UI_FONT_SMALL), 0);
        lv_obj_center(scan_lbl);
        page_style_button(scan_btn, UI_COLOR_PRIMARY, UI_COLOR_ON_PRIMARY, true);
        lv_obj_add_event_cb(scan_btn, scan_clicked_cb, LV_EVENT_CLICKED, NULL);
    }

    lv_obj_t *split = lv_obj_create(parent);
    if (split == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(split);
    lv_obj_set_width(split, LV_PCT(100));
    lv_obj_set_flex_grow(split, 1);
    lv_obj_set_flex_flow(split, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(split, UI_PAGE_GAP, 0);
    lv_obj_remove_flag(split, LV_OBJ_FLAG_SCROLLABLE);

    esp_err_t err = build_left_card(split);
    if (err != ESP_OK) {
        return err;
    }
    err = build_right_card(split);
    if (err != ESP_OK) {
        return err;
    }

    reload_scan_cache();
    refresh_status();
    refresh_scan_hint();

    (void)ui_event_bind_all(WIFI_MGR_EVENT, UI_PAGE_WIFI, 0);
    SYS_LOGD(TAG, "wifi bento page built");
    return ESP_OK;
}

static esp_err_t wifi_on_show(void)
{
    s_visible = true;
    s_cached_state = -1;
    s_cached_fixed_valid = false;
    reload_scan_cache();
    refresh_status();
    refresh_scan_hint();
    render_scan_window(true);
    (void)wifi_manager_start_scan();
    return ESP_OK;
}

static esp_err_t wifi_on_hide(void)
{
    s_visible = false;
    pass_overlay_close();
    rows_clear();
    window_gaps(0, 0, 0);
    scan_empty_hide();
    return ESP_OK;
}

static esp_err_t wifi_on_event(int32_t event_id, void *data)
{
    (void)data;
    if (event_id == WIFI_MGR_EVENT_SCAN_DONE) {
        reload_scan_cache();
        if (s_visible) {
            render_scan_window(true);
        }
    }
    if (!s_visible) {
        return ESP_OK;
    }
    refresh_scan_hint();
    refresh_status();
    return ESP_OK;
}

static esp_err_t wifi_on_tick(void)
{
    if (!s_visible) {
        return ESP_OK;
    }
    refresh_status();
    return ESP_OK;
}

const ui_page_t page_wifi = {
    .id = UI_PAGE_WIFI,
    .name = "wifi",
    .create = wifi_create,
    .on_show = wifi_on_show,
    .on_hide = wifi_on_hide,
    .on_event = wifi_on_event,
    .on_tick = wifi_on_tick,
    .tick_period_ms = 3000,
};
