/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "focus_service.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cJSON.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "http_router.h"
#include "th_bsp.h"

static const char *TAG = "focus";

ESP_EVENT_DEFINE_BASE(FOCUS_EVENT);

static bool s_initialized;
static StaticSemaphore_t s_lock_buf;
static SemaphoreHandle_t s_lock;
static esp_timer_handle_t s_timer;
static focus_snapshot_t s_snap;

/* ------------------------------------------------------------------------ */
/* Helpers                                                                   */
/* ------------------------------------------------------------------------ */

static int32_t today_key(void)
{
    if (!sys_time_synced()) {
        return 0;
    }
    const time_t now = (time_t)sys_time_ts();
    struct tm lt;
    if (localtime_r(&now, &lt) == NULL) {
        return 0;
    }
    return (lt.tm_year + 1900) * 10000 + (lt.tm_mon + 1) * 100 + lt.tm_mday;
}

static void stats_rollover_locked(void)
{
    const int32_t day = today_key();
    if (day == 0) {
        return;
    }
    const int32_t stored_day = sys_config_get_i32_or(SYS_KEY_FOCUS_DAY, 0);
    if (stored_day != day) {
        s_snap.today_sessions = 0;
        s_snap.today_minutes = 0;
        (void)sys_config_set_i32(SYS_KEY_FOCUS_DAY, day);
        (void)sys_config_set_i32(SYS_KEY_FOCUS_CNT, 0);
        (void)sys_config_set_i32(SYS_KEY_FOCUS_MIN, 0);
    }
}

static void timer_set_running(bool run)
{
    if (s_timer == NULL) {
        return;
    }
    if (run) {
        (void)esp_timer_stop(s_timer);
        (void)esp_timer_start_periodic(s_timer, 1000 * 1000);
    } else {
        (void)esp_timer_stop(s_timer);
    }
}

static const char *state_name(focus_state_t st)
{
    switch (st) {
    case FOCUS_STATE_RUNNING: return "running";
    case FOCUS_STATE_PAUSED:  return "paused";
    default:                  return "idle";
    }
}

static const char *phase_name(focus_phase_t ph)
{
    return (ph == FOCUS_PHASE_BREAK) ? "break" : "work";
}

/* ------------------------------------------------------------------------ */
/* 1 Hz Timer                                                                */
/* ------------------------------------------------------------------------ */

static void focus_tick_cb(void *arg)
{
    (void)arg;
    if (s_lock == NULL) {
        return;
    }

    bool completed = false;
    focus_completed_t done_evt;
    memset(&done_evt, 0, sizeof(done_evt));

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_snap.state != FOCUS_STATE_RUNNING) {
        timer_set_running(false);
        xSemaphoreGive(s_lock);
        return;
    }

    if (s_snap.remaining_sec > 0) {
        s_snap.remaining_sec--;
    }

    if (s_snap.remaining_sec == 0) {
        completed = true;
        done_evt.todo_id = s_snap.todo_id;
        done_evt.minutes = (s_snap.total_sec + 59) / 60;
        done_evt.was_work = (s_snap.phase == FOCUS_PHASE_WORK);
        strlcpy(done_evt.label, s_snap.label, sizeof(done_evt.label));

        if (done_evt.was_work) {
            stats_rollover_locked();
            s_snap.today_sessions++;
            s_snap.today_minutes += done_evt.minutes;
            s_snap.total_sessions++;
            const int32_t day = today_key();
            if (day != 0) {
                (void)sys_config_set_i32(SYS_KEY_FOCUS_DAY, day);
            }
            (void)sys_config_set_i32(SYS_KEY_FOCUS_CNT, (int32_t)s_snap.today_sessions);
            (void)sys_config_set_i32(SYS_KEY_FOCUS_MIN, (int32_t)s_snap.today_minutes);
            (void)sys_config_set_i32(SYS_KEY_FOCUS_TOT, (int32_t)s_snap.total_sessions);
        }

        s_snap.state = FOCUS_STATE_IDLE;
        s_snap.phase = done_evt.was_work ? FOCUS_PHASE_BREAK : FOCUS_PHASE_WORK;
        s_snap.total_sec = (s_snap.phase == FOCUS_PHASE_BREAK ? s_snap.break_min : s_snap.work_min) * 60;
        s_snap.remaining_sec = s_snap.total_sec;
        timer_set_running(false);
    }
    xSemaphoreGive(s_lock);

    if (completed) {
        (void)th_bsp_led_set(TH_BSP_LED_OFF);
        (void)sys_event_post_to(FOCUS_EVENT, FOCUS_EVENT_COMPLETED, &done_evt, sizeof(done_evt));
        (void)sys_event_post_to(FOCUS_EVENT, FOCUS_EVENT_CHANGED, NULL, 0);
        char payload[128];
        snprintf(payload, sizeof(payload), "{\"work\":%s,\"minutes\":%u,\"todo_id\":%u}",
                 done_evt.was_work ? "true" : "false", (unsigned)done_evt.minutes,
                 (unsigned)done_evt.todo_id);
        (void)sys_notify("focus_done", payload);
        (void)sys_notify("focus_changed", NULL);
        SYS_LOGI(TAG, "%s session completed (%u min)",
                 done_evt.was_work ? "focus" : "break", (unsigned)done_evt.minutes);
    } else {
        (void)sys_event_post_to(FOCUS_EVENT, FOCUS_EVENT_TICK, NULL, 0);
    }
}

/* ------------------------------------------------------------------------ */
/* Public API                                                                */
/* ------------------------------------------------------------------------ */

esp_err_t focus_get_snapshot(focus_snapshot_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_lock == NULL) {
        memset(out, 0, sizeof(*out));
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    stats_rollover_locked();
    *out = s_snap;
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

bool focus_is_active(void)
{
    if (s_lock == NULL) {
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const bool active = (s_snap.state != FOCUS_STATE_IDLE);
    xSemaphoreGive(s_lock);
    return active;
}

esp_err_t focus_start(uint32_t minutes, focus_phase_t phase, uint32_t todo_id, const char *label)
{
    if (s_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    stats_rollover_locked();

    uint32_t mins = minutes;
    if (mins == 0) {
        mins = (phase == FOCUS_PHASE_BREAK) ? s_snap.break_min : s_snap.work_min;
    }
    if (mins < 1) {
        mins = 1;
    } else if (mins > 180) {
        mins = 180;
    }

    s_snap.state = FOCUS_STATE_RUNNING;
    s_snap.phase = phase;
    s_snap.total_sec = mins * 60;
    s_snap.remaining_sec = s_snap.total_sec;
    s_snap.todo_id = todo_id;
    if (label != NULL && label[0] != '\0') {
        strlcpy(s_snap.label, label, sizeof(s_snap.label));
    } else {
        strlcpy(s_snap.label, (phase == FOCUS_PHASE_BREAK) ? "短休息" : "专注时光",
                sizeof(s_snap.label));
    }
    timer_set_running(true);
    xSemaphoreGive(s_lock);

    (void)th_bsp_led_set(phase == FOCUS_PHASE_WORK ? TH_BSP_LED_FOCUS : TH_BSP_LED_SYNC);
    (void)sys_event_post_to(FOCUS_EVENT, FOCUS_EVENT_CHANGED, NULL, 0);
    (void)sys_notify("focus_changed", NULL);
    SYS_LOGI(TAG, "started %s (%u min, todo #%u)", phase_name(phase), (unsigned)mins,
             (unsigned)todo_id);
    return ESP_OK;
}

esp_err_t focus_set_paused(bool paused)
{
    if (s_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    bool changed = false;
    focus_phase_t phase = FOCUS_PHASE_WORK;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (paused && s_snap.state == FOCUS_STATE_RUNNING) {
        s_snap.state = FOCUS_STATE_PAUSED;
        timer_set_running(false);
        changed = true;
    } else if (!paused && s_snap.state == FOCUS_STATE_PAUSED) {
        s_snap.state = FOCUS_STATE_RUNNING;
        phase = s_snap.phase;
        timer_set_running(true);
        changed = true;
    }
    xSemaphoreGive(s_lock);

    if (changed) {
        (void)th_bsp_led_set(paused ? TH_BSP_LED_OFF
                                    : (phase == FOCUS_PHASE_WORK ? TH_BSP_LED_FOCUS : TH_BSP_LED_SYNC));
        (void)sys_event_post_to(FOCUS_EVENT, FOCUS_EVENT_CHANGED, NULL, 0);
        (void)sys_notify("focus_changed", NULL);
    }
    return ESP_OK;
}

esp_err_t focus_pause_toggle(void)
{
    if (s_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const focus_state_t st = s_snap.state;
    xSemaphoreGive(s_lock);

    if (st == FOCUS_STATE_RUNNING) {
        return focus_set_paused(true);
    }
    if (st == FOCUS_STATE_PAUSED) {
        return focus_set_paused(false);
    }
    return ESP_ERR_INVALID_STATE;
}

esp_err_t focus_stop(void)
{
    if (s_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_snap.state = FOCUS_STATE_IDLE;
    s_snap.phase = FOCUS_PHASE_WORK;
    s_snap.total_sec = s_snap.work_min * 60;
    s_snap.remaining_sec = s_snap.total_sec;
    s_snap.todo_id = 0;
    strlcpy(s_snap.label, "专注时光", sizeof(s_snap.label));
    timer_set_running(false);
    xSemaphoreGive(s_lock);

    (void)th_bsp_led_set(TH_BSP_LED_OFF);
    (void)sys_event_post_to(FOCUS_EVENT, FOCUS_EVENT_CHANGED, NULL, 0);
    (void)sys_notify("focus_changed", NULL);
    return ESP_OK;
}

esp_err_t focus_skip(void)
{
    if (s_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    const focus_phase_t next_phase =
        (s_snap.phase == FOCUS_PHASE_WORK) ? FOCUS_PHASE_BREAK : FOCUS_PHASE_WORK;
    const uint32_t next_min =
        (next_phase == FOCUS_PHASE_BREAK) ? s_snap.break_min : s_snap.work_min;
    s_snap.state = FOCUS_STATE_IDLE;
    s_snap.phase = next_phase;
    s_snap.total_sec = next_min * 60;
    s_snap.remaining_sec = s_snap.total_sec;
    if (next_phase == FOCUS_PHASE_BREAK) {
        strlcpy(s_snap.label, "短休息", sizeof(s_snap.label));
    } else if (s_snap.todo_id == 0) {
        strlcpy(s_snap.label, "专注时光", sizeof(s_snap.label));
    }
    timer_set_running(false);
    xSemaphoreGive(s_lock);

    (void)th_bsp_led_set(TH_BSP_LED_OFF);
    (void)sys_event_post_to(FOCUS_EVENT, FOCUS_EVENT_CHANGED, NULL, 0);
    (void)sys_notify("focus_changed", NULL);
    return ESP_OK;
}

esp_err_t focus_set_defaults(uint32_t work_min, uint32_t break_min)
{
    if (s_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (work_min < 1) work_min = 1;
    if (work_min > 180) work_min = 180;
    if (break_min < 1) break_min = 1;
    if (break_min > 60) break_min = 60;

    (void)sys_config_set_i32(SYS_KEY_FOCUS_WORK, (int32_t)work_min);
    (void)sys_config_set_i32(SYS_KEY_FOCUS_BREAK, (int32_t)break_min);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_snap.work_min = work_min;
    s_snap.break_min = break_min;
    if (s_snap.state == FOCUS_STATE_IDLE) {
        s_snap.total_sec = (s_snap.phase == FOCUS_PHASE_BREAK ? break_min : work_min) * 60;
        s_snap.remaining_sec = s_snap.total_sec;
    }
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

/* ------------------------------------------------------------------------ */
/* HTTP Routes                                                               */
/* ------------------------------------------------------------------------ */

static esp_err_t reply_snapshot(httpd_req_t *req)
{
    focus_snapshot_t snap;
    (void)focus_get_snapshot(&snap);

    cJSON *root = cJSON_CreateObject();
    if (root == NULL) {
        return http_reply_esp_error(req, ESP_ERR_NO_MEM, "focus");
    }
    cJSON_AddStringToObject(root, "state", state_name(snap.state));
    cJSON_AddStringToObject(root, "phase", phase_name(snap.phase));
    cJSON_AddNumberToObject(root, "total_sec", (double)snap.total_sec);
    cJSON_AddNumberToObject(root, "remaining_sec", (double)snap.remaining_sec);
    cJSON_AddNumberToObject(root, "work_min", (double)snap.work_min);
    cJSON_AddNumberToObject(root, "break_min", (double)snap.break_min);
    cJSON_AddNumberToObject(root, "todo_id", (double)snap.todo_id);
    cJSON_AddStringToObject(root, "label", snap.label);
    cJSON_AddNumberToObject(root, "today_sessions", (double)snap.today_sessions);
    cJSON_AddNumberToObject(root, "today_minutes", (double)snap.today_minutes);
    cJSON_AddNumberToObject(root, "total_sessions", (double)snap.total_sessions);

    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (json == NULL) {
        return http_reply_esp_error(req, ESP_ERR_NO_MEM, "focus");
    }
    const esp_err_t err = http_reply_ok(req, json);
    cJSON_free(json);
    return err;
}

static esp_err_t focus_get_handler(httpd_req_t *req)
{
    return reply_snapshot(req);
}

static esp_err_t focus_start_post_handler(httpd_req_t *req)
{
    uint32_t minutes = 0;
    focus_phase_t phase = FOCUS_PHASE_WORK;
    uint32_t todo_id = 0;
    char label[FOCUS_LABEL_MAX] = { 0 };

    char *body = NULL;
    if (http_read_body(req, &body, NULL) == ESP_OK && body != NULL) {
        cJSON *root = sys_json_parse(body, 16);
        free(body);
        if (root != NULL && cJSON_IsObject(root)) {
            const cJSON *j_min = cJSON_GetObjectItemCaseSensitive(root, "minutes");
            if (cJSON_IsNumber(j_min) && j_min->valueint > 0) {
                minutes = (uint32_t)j_min->valueint;
            }
            const cJSON *j_phase = cJSON_GetObjectItemCaseSensitive(root, "phase");
            if (cJSON_IsString(j_phase) && j_phase->valuestring != NULL &&
                strcmp(j_phase->valuestring, "break") == 0) {
                phase = FOCUS_PHASE_BREAK;
            }
            const cJSON *j_tid = cJSON_GetObjectItemCaseSensitive(root, "todo_id");
            if (cJSON_IsNumber(j_tid) && j_tid->valueint > 0) {
                todo_id = (uint32_t)j_tid->valueint;
            }
            const cJSON *j_lbl = cJSON_GetObjectItemCaseSensitive(root, "label");
            if (cJSON_IsString(j_lbl) && j_lbl->valuestring != NULL) {
                strlcpy(label, j_lbl->valuestring, sizeof(label));
            }
            const cJSON *j_wm = cJSON_GetObjectItemCaseSensitive(root, "work_min");
            const cJSON *j_bm = cJSON_GetObjectItemCaseSensitive(root, "break_min");
            if (cJSON_IsNumber(j_wm) || cJSON_IsNumber(j_bm)) {
                focus_snapshot_t cur;
                (void)focus_get_snapshot(&cur);
                (void)focus_set_defaults(
                    cJSON_IsNumber(j_wm) ? (uint32_t)j_wm->valueint : cur.work_min,
                    cJSON_IsNumber(j_bm) ? (uint32_t)j_bm->valueint : cur.break_min);
            }
        }
        cJSON_Delete(root);
    }

    (void)focus_start(minutes, phase, todo_id, label);
    return reply_snapshot(req);
}

static esp_err_t focus_pause_post_handler(httpd_req_t *req)
{
    (void)focus_pause_toggle();
    return reply_snapshot(req);
}

static esp_err_t focus_stop_post_handler(httpd_req_t *req)
{
    (void)focus_stop();
    return reply_snapshot(req);
}

static esp_err_t focus_skip_post_handler(httpd_req_t *req)
{
    (void)focus_skip();
    return reply_snapshot(req);
}

/* ------------------------------------------------------------------------ */
/* Init                                                                      */
/* ------------------------------------------------------------------------ */

esp_err_t focus_service_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    if (s_lock == NULL) {
        return ESP_ERR_NO_MEM;
    }

    memset(&s_snap, 0, sizeof(s_snap));
    s_snap.state = FOCUS_STATE_IDLE;
    s_snap.phase = FOCUS_PHASE_WORK;
    s_snap.work_min = (uint32_t)sys_config_get_i32_or(SYS_KEY_FOCUS_WORK, FOCUS_DEFAULT_WORK_MIN);
    s_snap.break_min = (uint32_t)sys_config_get_i32_or(SYS_KEY_FOCUS_BREAK, FOCUS_DEFAULT_BREAK_MIN);
    if (s_snap.work_min < 1 || s_snap.work_min > 180) s_snap.work_min = FOCUS_DEFAULT_WORK_MIN;
    if (s_snap.break_min < 1 || s_snap.break_min > 60) s_snap.break_min = FOCUS_DEFAULT_BREAK_MIN;
    s_snap.total_sec = s_snap.work_min * 60;
    s_snap.remaining_sec = s_snap.total_sec;
    strlcpy(s_snap.label, "专注时光", sizeof(s_snap.label));

    s_snap.today_sessions = (uint32_t)sys_config_get_i32_or(SYS_KEY_FOCUS_CNT, 0);
    s_snap.today_minutes = (uint32_t)sys_config_get_i32_or(SYS_KEY_FOCUS_MIN, 0);
    s_snap.total_sessions = (uint32_t)sys_config_get_i32_or(SYS_KEY_FOCUS_TOT, 0);
    stats_rollover_locked();

    const esp_timer_create_args_t args = {
        .callback = focus_tick_cb,
        .arg = NULL,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "th_focus",
    };
    const esp_err_t err = esp_timer_create(&args, &s_timer);
    if (err != ESP_OK) {
        SYS_LOGE(TAG, "timer create failed: %s", esp_err_to_name(err));
        return err;
    }

    (void)http_router_register("/api/v1/focus", HTTP_GET, focus_get_handler);
    (void)http_router_register("/api/v1/focus/start", HTTP_POST, focus_start_post_handler);
    (void)http_router_register("/api/v1/focus/pause", HTTP_POST, focus_pause_post_handler);
    (void)http_router_register("/api/v1/focus/stop", HTTP_POST, focus_stop_post_handler);
    (void)http_router_register("/api/v1/focus/skip", HTTP_POST, focus_skip_post_handler);

    s_initialized = true;
    SYS_LOGI(TAG, "ready (%u/%u min, today %u sessions)",
             (unsigned)s_snap.work_min, (unsigned)s_snap.break_min,
             (unsigned)s_snap.today_sessions);
    return ESP_OK;
}
