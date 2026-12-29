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
#include "freertos/task.h"

#include "http_router.h"
#include "th_bsp.h"

static const char *TAG = "focus";

ESP_EVENT_DEFINE_BASE(FOCUS_EVENT);

/*
 * 统计落盘（R07/R08）。
 *
 * 旧实现把 NVS 写放在两条热路径上：1 Hz 的 esp_timer 回调（持 s_lock 做 4 次
 * sys_config_set_i32，每次都 nvs_commit）和 focus_get_snapshot()（LVGL 任务里
 * 1 Hz 调用，里面 stats_rollover_locked() 会读 NVS、跨天时再写 3 次）。
 * 现在两条路径都只碰内存：计数变了只置 s_stats_dirty 并唤醒这个低优先级
 * 任务，由它在**不持 s_lock** 时把 DAY/CNT/MIN/TOT 写进 NVS。
 */
#define FOCUS_SAVE_TASK_STACK  3072
#define FOCUS_SAVE_TASK_PRIO   2
/** 合并短时间内的多次触发（例如「完成」紧跟着一次「开始」）。 */
#define FOCUS_SAVE_DEBOUNCE_MS 300
/** esp_timer 回调里允许等状态锁的上限：拿不到就跳过这一秒，绝不无界等待。 */
#define FOCUS_LOCK_TIMEOUT_MS  50

static bool s_initialized;
static StaticSemaphore_t s_lock_buf;
static SemaphoreHandle_t s_lock;
static esp_timer_handle_t s_timer;
static focus_snapshot_t s_snap;

/** true = 内存里的统计比 NVS 新，等 worker 落盘。 */
static volatile bool s_stats_dirty;
/** true = 内存里的默认工作/休息时长比 NVS 新，等 worker 落盘。 */
static volatile bool s_defaults_dirty;
static TaskHandle_t s_save_task;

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

/**
 * @brief 跨天归零。**纯内存**：不读、不写 NVS（R08）。
 *
 * 由 1 Hz tick（以及 focus_start）在持有 s_lock 时调用。日期记在
 * s_snap.day_key 里；真落盘只置 s_stats_dirty，交给 focus_save_worker()。
 */
static void stats_rollover_locked(void)
{
    const int32_t day = today_key();
    if (day == 0 || s_snap.day_key == day) {
        return;
    }

    if (s_snap.day_key != 0) {
        /* 确实是新的一天：清零内存里的「今日」计数。
         * day_key == 0 表示这是开机后第一次拿到日期（或者 NVS 里没有记录），
         * 此时计数本就该保持开机读出来的值，只记账不清零。 */
        s_snap.today_sessions = 0;
        s_snap.today_minutes = 0;
        s_stats_dirty = true;
    }
    s_snap.day_key = day;
}

static StaticSemaphore_t s_save_lock_buf;
static SemaphoreHandle_t s_save_lock;
static void focus_save_worker(void *arg);

/**
 * @brief 唤醒落盘 worker（按需创建，空闲 10 s 后自动退出释放栈）。
 *
 * 可以在持 s_lock 或不持锁时调用：仅使用独立的 s_save_lock。
 */
static void focus_save_request(void)
{
    if (s_save_lock == NULL) {
        return;
    }
    xSemaphoreTake(s_save_lock, portMAX_DELAY);
    if (s_save_task == NULL) {
        if (xTaskCreate(focus_save_worker, "th_focus_save", FOCUS_SAVE_TASK_STACK,
                        NULL, FOCUS_SAVE_TASK_PRIO, &s_save_task) != pdPASS) {
            s_save_task = NULL;
            xSemaphoreGive(s_save_lock);
            SYS_LOGW(TAG, "no task for the stats writer; daily stats stay in memory only");
            return;
        }
    }
    TaskHandle_t task = s_save_task;
    xSemaphoreGive(s_save_lock);
    xTaskNotifyGive(task);
}

/**
 * @brief 低优先级统计落盘任务（R07）。
 *
 * 不持 s_lock 写 NVS：sys_config_set_i32() 会拿 sys_config 自己的锁并
 * nvs_commit()，那是 flash 操作。写完后空闲 10 s 自动退出释放内部 RAM 栈。
 */
static void focus_save_worker(void *arg)
{
    (void)arg;

    for (;;) {
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(10000)) == 0) {
            xSemaphoreTake(s_save_lock, portMAX_DELAY);
            if (!s_stats_dirty && !s_defaults_dirty && ulTaskNotifyTake(pdTRUE, 0) == 0) {
                s_save_task = NULL;
                xSemaphoreGive(s_save_lock);
                vTaskDelete(NULL);
            }
            xSemaphoreGive(s_save_lock);
        }

        /* 合并紧跟其后的多次触发。 */
        vTaskDelay(pdMS_TO_TICKS(FOCUS_SAVE_DEBOUNCE_MS));
        (void)ulTaskNotifyTake(pdTRUE, 0);

        int32_t day = 0;
        int32_t sessions = 0;
        int32_t minutes = 0;
        int32_t total = 0;
        uint32_t work_min = 0;
        uint32_t break_min = 0;
        bool write_stats = false;
        bool write_defaults = false;

        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (s_stats_dirty) {
            s_stats_dirty = false;
            write_stats = true;
            day = s_snap.day_key;
            sessions = (int32_t)s_snap.today_sessions;
            minutes = (int32_t)s_snap.today_minutes;
            total = (int32_t)s_snap.total_sessions;
        }
        if (s_defaults_dirty) {
            s_defaults_dirty = false;
            write_defaults = true;
            work_min = s_snap.work_min;
            break_min = s_snap.break_min;
        }
        xSemaphoreGive(s_lock);

        if (!write_stats && !write_defaults) {
            continue;
        }

        if (write_defaults) {
            esp_err_t derr = sys_config_set_i32(SYS_KEY_FOCUS_WORK, (int32_t)work_min);
            if (derr == ESP_OK) {
                derr = sys_config_set_i32(SYS_KEY_FOCUS_BREAK, (int32_t)break_min);
            }
            if (derr != ESP_OK) {
                SYS_LOGW(TAG, "defaults not persisted (%s); will retry", esp_err_to_name(derr));
                xSemaphoreTake(s_lock, portMAX_DELAY);
                s_defaults_dirty = true;
                xSemaphoreGive(s_lock);
            }
        }

        if (write_stats) {
            esp_err_t err = ESP_OK;
            if (day != 0) {
                err = sys_config_set_i32(SYS_KEY_FOCUS_DAY, day);
            }
            if (err == ESP_OK) {
                err = sys_config_set_i32(SYS_KEY_FOCUS_CNT, sessions);
            }
            if (err == ESP_OK) {
                err = sys_config_set_i32(SYS_KEY_FOCUS_MIN, minutes);
            }
            if (err == ESP_OK) {
                err = sys_config_set_i32(SYS_KEY_FOCUS_TOT, total);
            }

            if (err != ESP_OK) {
                SYS_LOGW(TAG, "stats not persisted (%s); will retry", esp_err_to_name(err));
                xSemaphoreTake(s_lock, portMAX_DELAY);
                s_stats_dirty = true;
                xSemaphoreGive(s_lock);
            }
        }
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

    /*
     * R07：esp_timer 回调里**不能无界等锁**。定时器任务是所有 esp_timer
     * 用户共用的，卡在这里等于拖垮整个定时器子系统。等不到就跳过这一秒：
     * 下一拍照样会来，remaining_sec 最多少走一格。
     */
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(FOCUS_LOCK_TIMEOUT_MS)) != pdTRUE) {
        SYS_LOGW(TAG, "tick skipped: state lock is busy");
        return;
    }

    /* 日切检测放在 tick（R08）：纯内存，不碰 NVS。 */
    stats_rollover_locked();
    bool dirty = s_stats_dirty;

    if (s_snap.state != FOCUS_STATE_RUNNING) {
        timer_set_running(false);
        xSemaphoreGive(s_lock);
        if (dirty) {
            focus_save_request();
        }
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
            s_snap.today_sessions++;
            s_snap.today_minutes += done_evt.minutes;
            s_snap.total_sessions++;
            /* 计数变了：只置脏 + 让 worker 去写，tick 里绝不做 NVS/flash。 */
            s_stats_dirty = true;
            dirty = true;
        }

        s_snap.state = FOCUS_STATE_IDLE;
        s_snap.phase = done_evt.was_work ? FOCUS_PHASE_BREAK : FOCUS_PHASE_WORK;
        s_snap.total_sec = (s_snap.phase == FOCUS_PHASE_BREAK ? s_snap.break_min : s_snap.work_min) * 60;
        s_snap.remaining_sec = s_snap.total_sec;
        timer_set_running(false);
    }
    xSemaphoreGive(s_lock);

    if (dirty) {
        /* 只发任务通知：真正的 4 次 sys_config_set_i32 在 worker 里。 */
        focus_save_request();
    }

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
    /*
     * R07：这是 LVGL 任务里 1 Hz 的热路径，只做锁内 memcpy。
     * 不读不写 NVS（旧代码在这里 stats_rollover_locked()，跨天时会做
     * 1 次 NVS 读 + 3 次 NVS 写，每次写都要 nvs_commit()，UI 会卡在 flash 上）。
     * 日切已挪到 1 Hz tick 的纯内存判断，落盘由 th_focus_save 异步完成。
     */
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(out, &s_snap, sizeof(*out));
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

    /*
     * R38：RUNNING 时不再静默覆盖当前会话。
     *
     * 旧行为是「再点一次开始 → todo/label/剩余时间被悄悄换掉」，用户的
     * 计时凭空重置。现在直接拒绝，调用方（HTTP 回 409、UI 的 page_focus
     * 本来就只在 IDLE 调用）自己决定怎么提示。
     *
     * 只拦 RUNNING：PAUSED 状态允许重新开始，break 阶段（alert_start_break_cb
     * 在 COMPLETED 之后调用，此时已经是 IDLE）也不受影响。
     */
    if (s_snap.state == FOCUS_STATE_RUNNING) {
        xSemaphoreGive(s_lock);
        SYS_LOGW(TAG, "start ignored: a session is already running");
        return ESP_ERR_INVALID_STATE;
    }

    /* 纯内存的日切（不碰 NVS）；落盘统一由 worker 做。 */
    stats_rollover_locked();
    const bool dirty = s_stats_dirty;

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

    if (dirty) {
        focus_save_request();
    }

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
    /* 状态迁移统一唤醒落盘 worker（它自己判断有没有东西要写）。 */
    focus_save_request();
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
    focus_save_request();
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
    focus_save_request();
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

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_snap.work_min = work_min;
    s_snap.break_min = break_min;
    if (s_snap.state == FOCUS_STATE_IDLE) {
        s_snap.total_sec = (s_snap.phase == FOCUS_PHASE_BREAK ? break_min : work_min) * 60;
        s_snap.remaining_sec = s_snap.total_sec;
    }
    s_defaults_dirty = true;
    xSemaphoreGive(s_lock);

    focus_save_request();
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

    /*
     * 先看一眼状态：既然 RUNNING 时的 start 会被拒绝，就不该在拒绝之前
     * 先把 work_min/break_min 写进 NVS（那是对本次请求的副作用）。
     */
    focus_snapshot_t before;
    if (focus_get_snapshot(&before) == ESP_OK && before.state == FOCUS_STATE_RUNNING) {
        return http_reply_err(req, 409, "a focus session is already running");
    }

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

    const esp_err_t start_err = focus_start(minutes, phase, todo_id, label);
    if (start_err == ESP_ERR_INVALID_STATE) {
        /*
         * R38：RUNNING 时拒绝覆盖，回 409 Conflict。
         *
         * 响应体选择「错误 JSON」而不是「当前快照」：前端必须知道这次点击
         * **没有生效**；把 200 + 快照回回去会让人以为切换成功了。当前状态
         * 由下一次 GET /api/v1/focus 拉取（协议字段一个都没改）。
         * 这里再判一次是因为上面的状态检查和 focus_start 之间可能有别的
         * 任务抢先开始会话（HTTP 与 UI 都会调 focus_start）。
         */
        return http_reply_err(req, 409, "a focus session is already running");
    }
    if (start_err != ESP_OK) {
        return http_reply_esp_error(req, start_err, "focus start");
    }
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
    /* 一次性把「这些计数属于哪一天」读进内存（R08）；之后日切只看内存。 */
    s_snap.day_key = sys_config_get_i32_or(SYS_KEY_FOCUS_DAY, 0);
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

    s_save_lock = xSemaphoreCreateMutexStatic(&s_save_lock_buf);
    if (s_stats_dirty) {
        /* 开机时已经完成了一次日切：按需拉起 worker 写回 NVS，写完自动退出。 */
        focus_save_request();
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
