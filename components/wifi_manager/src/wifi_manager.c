/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "wifi_manager.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi_default.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/ip_addr.h"

#include "th_bsp.h"

static const char *TAG = "wifi";

ESP_EVENT_DEFINE_BASE(WIFI_MGR_EVENT);

#ifndef CONFIG_TODOHELPER_WIFI_RECONNECT_ATTEMPTS
#define CONFIG_TODOHELPER_WIFI_RECONNECT_ATTEMPTS 5
#endif
#ifndef CONFIG_TODOHELPER_WIFI_RECONNECT_DELAY_MS
#define CONFIG_TODOHELPER_WIFI_RECONNECT_DELAY_MS 3000
#endif
#ifndef CONFIG_TODOHELPER_WIFI_SCAN_MAX_APS
#define CONFIG_TODOHELPER_WIFI_SCAN_MAX_APS 24
#endif

#define WIFI_SCAN_CACHE_MAX           CONFIG_TODOHELPER_WIFI_SCAN_MAX_APS
#define WIFI_BLOCKING_SCAN_TIMEOUT_MS 15000
#define WIFI_WORKER_TASK_STACK        (4 * 1024)
#define WIFI_WORKER_TASK_PRIO         5
#define WIFI_WORKER_IDLE_EXIT_MS      15000
#define WIFI_CONNECT_TIMEOUT_MS       20000
#define WIFI_DHCP_RETRY_TIMEOUT_MS    15000
#define WIFI_HEALTH_PERIOD_US         (30ULL * 1000ULL * 1000ULL)
#define WIFI_RECONNECT_MAX_DELAY_MS   60000U
#define WIFI_RECONNECT_JITTER_MS      500U
/** Soft-reset the WiFi driver every N consecutive failures to clear wedged PHY/PMKSA state. */
#define WIFI_SOFT_RESET_EVERY         6U
/** Internal driver retries per esp_wifi_connect() before reporting disconnect. */
#define WIFI_STA_FAILURE_RETRY_CNT    3

static void wifi_worker(void *arg);
static void push_status(void);
static void apply_address_config(void);
static void schedule_reconnect(uint32_t delay_ms);
static void arm_connect_timer(uint32_t timeout_ms);
static void disarm_connect_timer(void);
static void disarm_reconnect_timer(void);

static bool s_initialized;
static esp_netif_t *s_netif;

/**
 * Worker plumbing.
 *
 * All slow or stack-heavy WiFi operations (scan result collection, automatic
 * reconnect, driver soft-reset, DHCP stall recovery) run on an on-demand worker
 * task with a 4 KB internal-RAM stack that exits after 15 s of idle time.
 *
 * This keeps:
 *  - `sys_evt` (~4 KB shared stack) fast and safe from stack overflow;
 *  - `esp_timer` free of blocking WiFi / LED / delay calls;
 *  - internal RAM free once the link settles (no permanently resident thread);
 *  - scan / reconnect / soft-reset strictly serialized against each other.
 */
static SemaphoreHandle_t s_scan_done;      /* worker -> blocking scan waiter */
static QueueHandle_t s_worker_cmd;         /* commands for wifi_worker */
static TaskHandle_t s_worker_task;
static StaticSemaphore_t s_worker_lock_buf;
static SemaphoreHandle_t s_worker_lock;
static StaticSemaphore_t s_state_lock_buf;
static SemaphoreHandle_t s_state_lock;
static StaticSemaphore_t s_op_lock_buf;
static SemaphoreHandle_t s_op_lock;

static esp_timer_handle_t s_prescan_timer;
static esp_timer_handle_t s_reconnect_timer;
static esp_timer_handle_t s_connect_timer;
static esp_timer_handle_t s_health_timer;

typedef enum {
    WIFI_CMD_SCAN_START,     /**< ask the radio to start an async scan */
    WIFI_CMD_SCAN_COLLECT,   /**< copy scan results and run deferred reconnect if any */
    WIFI_CMD_RECONNECT,      /**< attempt automatic reconnect (with periodic soft reset) */
    WIFI_CMD_CHECK_STALL,    /**< recover stalled connect / missing DHCP / silent drop */
} wifi_cmd_t;

static wifi_mgr_state_t s_state = WIFI_MGR_DISCONNECTED;
static char s_ssid[WIFI_MANAGER_SSID_MAX + 1];
static char s_pass[WIFI_MANAGER_PASS_MAX + 1];

/*
 * A static address for the station (empty = DHCP).
 *
 * The gateway and netmask are learned from the last DHCP lease so the user only
 * has to supply the static IP address.
 */
static char s_static_ip[16];
static char s_static_gw[16];
static char s_static_mask[16];
static char s_static_dns[16];
static char s_ip[16] = "0.0.0.0";
static int8_t s_rssi;
static uint8_t s_last_reason;

/* Reconnect & link-health state (protected by s_state_lock). */
static bool s_allow_reconnect;
static bool s_associated;
static bool s_has_ip;
static bool s_scanning;
static bool s_connect_deferred;
static bool s_connecting_in_flight;
static bool s_reconnect_scheduled;
static bool s_suppress_disconnect;
static bool s_failed_notified;
static bool s_dhcp_retried;
static uint32_t s_reconnect_attempts;
static uint32_t s_conn_gen;
static uint8_t s_health_miss;

static EXT_RAM_BSS_ATTR wifi_ap_info_t s_scan_cache[WIFI_SCAN_CACHE_MAX];
static size_t s_scan_count;

/* ------------------------------------------------------------------------- */
/* Small helpers                                                             */
/* ------------------------------------------------------------------------- */

static inline void state_lock(void)
{
    if (s_state_lock != NULL) {
        (void)xSemaphoreTake(s_state_lock, portMAX_DELAY);
    }
}

static inline void state_unlock(void)
{
    if (s_state_lock != NULL) {
        (void)xSemaphoreGive(s_state_lock);
    }
}

static inline void op_lock(void)
{
    if (s_op_lock != NULL) {
        (void)xSemaphoreTake(s_op_lock, portMAX_DELAY);
    }
}

static inline void op_unlock(void)
{
    if (s_op_lock != NULL) {
        (void)xSemaphoreGive(s_op_lock);
    }
}

const char *wifi_manager_state_name(wifi_mgr_state_t state)
{
    switch (state) {
    case WIFI_MGR_DISCONNECTED:
        return "disconnected";
    case WIFI_MGR_CONNECTING:
        return "connecting";
    case WIFI_MGR_CONNECTED:
        return "connected";
    case WIFI_MGR_FAILED:
        return "failed";
    default:
        return "unknown";
    }
}

static const char *disconnect_reason_name(uint8_t reason)
{
    switch (reason) {
    case WIFI_REASON_UNSPECIFIED:              return "UNSPECIFIED";
    case WIFI_REASON_AUTH_EXPIRE:              return "AUTH_EXPIRE";
    case WIFI_REASON_AUTH_LEAVE:               return "AUTH_LEAVE";
    case WIFI_REASON_DISASSOC_DUE_TO_INACTIVITY: return "INACTIVITY";
    case WIFI_REASON_ASSOC_TOOMANY:            return "ASSOC_TOOMANY";
    case WIFI_REASON_CLASS2_FRAME_FROM_NONAUTH_STA:  return "NOT_AUTHED";
    case WIFI_REASON_CLASS3_FRAME_FROM_NONASSOC_STA: return "NOT_ASSOCED";
    case WIFI_REASON_ASSOC_LEAVE:              return "ASSOC_LEAVE";
    case WIFI_REASON_MIC_FAILURE:              return "MIC_FAILURE";
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:   return "4WAY_HANDSHAKE_TIMEOUT";
    case WIFI_REASON_GROUP_KEY_UPDATE_TIMEOUT: return "GROUP_KEY_TIMEOUT";
    case WIFI_REASON_BEACON_TIMEOUT:           return "BEACON_TIMEOUT";
    case WIFI_REASON_NO_AP_FOUND:              return "NO_AP_FOUND";
    case WIFI_REASON_AUTH_FAIL:                return "AUTH_FAIL";
    case WIFI_REASON_ASSOC_FAIL:               return "ASSOC_FAIL";
    case WIFI_REASON_HANDSHAKE_TIMEOUT:        return "HANDSHAKE_TIMEOUT";
    case WIFI_REASON_CONNECTION_FAIL:          return "CONNECTION_FAIL";
    case WIFI_REASON_AP_TSF_RESET:             return "AP_TSF_RESET";
    case WIFI_REASON_ROAMING:                  return "ROAMING";
    default:                                   return "OTHER";
    }
}

static bool is_auth_failure_reason(uint8_t reason)
{
    switch (reason) {
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_MIC_FAILURE:
        return true;
    default:
        return false;
    }
}

/**
 * Exponential backoff delay for reconnect attempts.
 *
 * Fast phase recovers brief router glitches in ~1-8 s; persistent slow phase
 * backs off up to 60 s and never gives up so outages of minutes or hours still
 * self-heal without user intervention.
 */
static uint32_t compute_reconnect_delay_ms(uint32_t attempt_index, uint8_t reason,
                                           bool failed_notified)
{
    if (failed_notified && is_auth_failure_reason(reason)) {
        return WIFI_RECONNECT_MAX_DELAY_MS + (esp_random() % WIFI_RECONNECT_JITTER_MS);
    }

    const uint32_t base = (uint32_t)CONFIG_TODOHELPER_WIFI_RECONNECT_DELAY_MS;
    uint32_t delay_ms;

    switch (attempt_index) {
    case 0:
        delay_ms = (base < 1000U) ? base : 1000U;
        break;
    case 1:
        delay_ms = (base < 2000U) ? base : 2000U;
        break;
    case 2:
        delay_ms = base;
        break;
    case 3:
        delay_ms = (base > 5000U) ? base : 5000U;
        break;
    case 4:
        delay_ms = (base > 8000U) ? base : 8000U;
        break;
    case 5:
        delay_ms = 15000U;
        break;
    case 6:
        delay_ms = 30000U;
        break;
    default:
        delay_ms = WIFI_RECONNECT_MAX_DELAY_MS;
        break;
    }

    if (delay_ms > WIFI_RECONNECT_MAX_DELAY_MS) {
        delay_ms = WIFI_RECONNECT_MAX_DELAY_MS;
    }
    return delay_ms + (esp_random() % WIFI_RECONNECT_JITTER_MS);
}

static void build_sta_config(wifi_config_t *cfg, const char *ssid, const char *password)
{
    memset(cfg, 0, sizeof(*cfg));
    strlcpy((char *)cfg->sta.ssid, ssid, sizeof(cfg->sta.ssid));
    if (password != NULL && password[0] != '\0') {
        strlcpy((char *)cfg->sta.password, password, sizeof(cfg->sta.password));
        cfg->sta.threshold.authmode = WIFI_AUTH_WPA_PSK;
    } else {
        cfg->sta.threshold.authmode = WIFI_AUTH_OPEN;
    }
    /* Full-channel scan sorted by RSSI avoids getting stuck on a stale channel
     * or weak Mesh node after a router reboot / channel hop. */
    cfg->sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    cfg->sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    cfg->sta.failure_retry_cnt = WIFI_STA_FAILURE_RETRY_CNT;
    cfg->sta.pmf_cfg.capable = true;
    cfg->sta.pmf_cfg.required = false;
}

static bool netif_has_ipv4(void)
{
    if (s_netif == NULL) {
        return false;
    }
    esp_netif_ip_info_t info = { 0 };
    return (esp_netif_get_ip_info(s_netif, &info) == ESP_OK && info.ip.addr != 0);
}

/* ------------------------------------------------------------------------- */
/* sys_status publication                                                    */
/* ------------------------------------------------------------------------- */

typedef struct {
    wifi_mgr_state_t state;
    char ip[16];
    char ssid[WIFI_MANAGER_SSID_MAX + 1];
    int8_t rssi;
    bool online;
} status_push_t;

static void status_mutator(sys_status_t *st, void *arg)
{
    const status_push_t *push = (const status_push_t *)arg;
    st->wifi_connected = (push->state == WIFI_MGR_CONNECTED);
    st->wifi_connecting = (push->state == WIFI_MGR_CONNECTING);
    st->online = push->online;
    st->wifi_rssi = push->rssi;
    strlcpy(st->wifi_ssid, push->ssid, sizeof(st->wifi_ssid));
    strlcpy(st->wifi_ip, push->ip, sizeof(st->wifi_ip));
}

static void push_status(void)
{
    status_push_t push;
    state_lock();
    push.state = s_state;
    strlcpy(push.ip, s_ip, sizeof(push.ip));
    strlcpy(push.ssid, s_ssid, sizeof(push.ssid));
    push.rssi = s_rssi;
    push.online = (s_state == WIFI_MGR_CONNECTED && s_has_ip);
    state_unlock();

    (void)sys_status_update(status_mutator, &push);
}

static void set_state(wifi_mgr_state_t state)
{
    state_lock();
    const bool changed = (s_state != state);
    s_state = state;
    state_unlock();

    if (!changed) {
        return;
    }
    SYS_LOGI(TAG, "state -> %s", wifi_manager_state_name(state));

    switch (state) {
    case WIFI_MGR_CONNECTING:
    case WIFI_MGR_CONNECTED:
        (void)th_bsp_led_set_base(TH_BSP_LED_WIFI);
        break;
    case WIFI_MGR_FAILED:
        (void)th_bsp_led_set_base(TH_BSP_LED_STANDBY);
        (void)th_bsp_led_set(TH_BSP_LED_ERROR);
        break;
    case WIFI_MGR_DISCONNECTED:
    default:
        (void)th_bsp_led_set_base(TH_BSP_LED_STANDBY);
        (void)th_bsp_led_set(TH_BSP_LED_OFF);
        break;
    }

    push_status();
}

static void update_rssi(void)
{
    wifi_ap_record_t ap = { 0 };
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        state_lock();
        s_rssi = ap.rssi;
        state_unlock();
    }
}

static bool stored_credentials(char *ssid, size_t ssid_len, char *pass, size_t pass_len)
{
    ssid[0] = '\0';
    pass[0] = '\0';

    if (sys_config_get_str(SYS_KEY_WIFI_SSID, ssid, ssid_len) != ESP_OK || ssid[0] == '\0') {
        return false;
    }
    /* An open network legitimately has no stored password. */
    (void)sys_config_get_str_or(SYS_KEY_WIFI_PASS, pass, pass_len, "");
    return true;
}

/* ------------------------------------------------------------------------- */
/* Worker dispatch & timers                                                  */
/* ------------------------------------------------------------------------- */

static void worker_enqueue(wifi_cmd_t cmd)
{
    if (s_worker_cmd == NULL) {
        return;
    }
    if (xQueueSend(s_worker_cmd, &cmd, 0) != pdTRUE) {
        SYS_LOGW(TAG, "worker queue full, dropping cmd %d", (int)cmd);
        return;
    }
    if (s_worker_lock == NULL) {
        return;
    }
    xSemaphoreTake(s_worker_lock, portMAX_DELAY);
    if (s_worker_task == NULL) {
        if (xTaskCreate(wifi_worker, "th_wifi_wrk",
                        WIFI_WORKER_TASK_STACK, NULL,
                        WIFI_WORKER_TASK_PRIO, &s_worker_task) != pdPASS) {
            s_worker_task = NULL;
            SYS_LOGW(TAG, "cannot create wifi worker");
        }
    }
    xSemaphoreGive(s_worker_lock);
}

static void disarm_reconnect_timer(void)
{
    if (s_reconnect_timer != NULL) {
        (void)esp_timer_stop(s_reconnect_timer);
    }
    state_lock();
    s_reconnect_scheduled = false;
    state_unlock();
}

static void disarm_connect_timer(void)
{
    if (s_connect_timer != NULL) {
        (void)esp_timer_stop(s_connect_timer);
    }
}

static void arm_connect_timer(uint32_t timeout_ms)
{
    if (s_connect_timer == NULL) {
        return;
    }
    (void)esp_timer_stop(s_connect_timer);
    (void)esp_timer_start_once(s_connect_timer, (uint64_t)timeout_ms * 1000ULL);
}

static void schedule_reconnect(uint32_t delay_ms)
{
    state_lock();
    const bool allow = s_allow_reconnect;
    state_unlock();

    if (!allow || s_reconnect_timer == NULL) {
        return;
    }
    if (delay_ms < 250U) {
        delay_ms = 250U;
    }

    (void)esp_timer_stop(s_reconnect_timer);
    const esp_err_t err = esp_timer_start_once(s_reconnect_timer, (uint64_t)delay_ms * 1000ULL);
    if (err == ESP_OK) {
        state_lock();
        s_reconnect_scheduled = true;
        state_unlock();
    } else {
        SYS_LOGW(TAG, "cannot start reconnect timer: %s", esp_err_to_name(err));
    }
}

static void prescan_timer_cb(void *arg)
{
    (void)arg;
    worker_enqueue(WIFI_CMD_SCAN_START);
}

static void reconnect_timer_cb(void *arg)
{
    (void)arg;
    state_lock();
    s_reconnect_scheduled = false;
    const bool allow = s_allow_reconnect;
    const bool has_ip = s_has_ip;
    state_unlock();

    if (!allow || has_ip) {
        return;
    }
    worker_enqueue(WIFI_CMD_RECONNECT);
}

static void connect_timeout_cb(void *arg)
{
    (void)arg;
    state_lock();
    const bool allow = s_allow_reconnect;
    const bool has_ip = s_has_ip;
    state_unlock();

    if (!allow || has_ip) {
        return;
    }
    worker_enqueue(WIFI_CMD_CHECK_STALL);
}

/**
 * Periodic link monitor and self-healing safety net.
 *
 * Runs on esp_timer every 30 s:
 *  - refreshes RSSI into sys_status while connected;
 *  - catches silent AP drops where no DISCONNECTED event arrived;
 *  - catches any edge case where auto-reconnect is armed without an active
 *    timer, scan, or in-flight connect attempt.
 */
static void health_timer_cb(void *arg)
{
    (void)arg;

    wifi_ap_record_t ap = { 0 };
    const esp_err_t err = esp_wifi_sta_get_ap_info(&ap);

    bool need_check_stall = false;
    bool need_kick_reconnect = false;
    wifi_mgr_state_t cur_state;
    char ip_copy[16];
    int8_t rssi_copy;

    state_lock();
    if (err == ESP_OK) {
        s_rssi = ap.rssi;
        s_health_miss = 0;
    } else if (s_state == WIFI_MGR_CONNECTED) {
        s_health_miss++;
        if (s_health_miss >= 2) {
            need_check_stall = true;
            s_health_miss = 0;
        }
    }

    if (s_state == WIFI_MGR_CONNECTED && !netif_has_ipv4()) {
        need_check_stall = true;
    }

    if (s_allow_reconnect && !s_has_ip &&
        !s_reconnect_scheduled && !s_connecting_in_flight && !s_scanning) {
        need_kick_reconnect = true;
    }

    cur_state = s_state;
    strlcpy(ip_copy, s_ip, sizeof(ip_copy));
    rssi_copy = s_rssi;
    state_unlock();

    SYS_LOGI(TAG, "link: state=%s ap_info=%s rssi=%d ip=%s uptime=%llu s",
             wifi_manager_state_name(cur_state), esp_err_to_name(err),
             (int)rssi_copy, ip_copy, (unsigned long long)(sys_time_ms() / 1000));

    if (cur_state == WIFI_MGR_CONNECTED) {
        push_status();
    }

    if (need_check_stall) {
        SYS_LOGW(TAG, "health check detected silent link/IP loss, triggering recovery");
        worker_enqueue(WIFI_CMD_CHECK_STALL);
    } else if (need_kick_reconnect) {
        SYS_LOGW(TAG, "health check found idle reconnect loop, kicking reconnect");
        worker_enqueue(WIFI_CMD_RECONNECT);
    }
}

/* ------------------------------------------------------------------------- */
/* Scan collection & worker actions                                          */
/* ------------------------------------------------------------------------- */

static void scan_collect(void)
{
    uint16_t num = 0;
    if (esp_wifi_scan_get_ap_num(&num) != ESP_OK) {
        num = 0;
    }
    if (num > WIFI_SCAN_CACHE_MAX) {
        num = WIFI_SCAN_CACHE_MAX;
    }
    if (num == 0) {
        s_scan_count = 0;
        SYS_LOGI(TAG, "scan done: 0 AP(s)");
        return;
    }

    const size_t bytes = (size_t)num * sizeof(wifi_ap_record_t);
    wifi_ap_record_t *records = (wifi_ap_record_t *)heap_caps_malloc_prefer(
        bytes, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (records == NULL) {
        records = (wifi_ap_record_t *)malloc(bytes);
    }
    if (records == NULL) {
        SYS_LOGW(TAG, "no memory for %u scan records; keeping the previous cache",
                 (unsigned)num);
        return;
    }

    uint16_t got = num;
    const esp_err_t err = esp_wifi_scan_get_ap_records(&got, records);
    if (err == ESP_OK) {
        if (got > WIFI_SCAN_CACHE_MAX) {
            got = WIFI_SCAN_CACHE_MAX;
        }
        for (uint16_t i = 0; i < got; i++) {
            memset(&s_scan_cache[i], 0, sizeof(s_scan_cache[i]));
            strlcpy(s_scan_cache[i].ssid, (const char *)records[i].ssid,
                    sizeof(s_scan_cache[i].ssid));
            s_scan_cache[i].rssi = records[i].rssi;
            s_scan_cache[i].authmode = records[i].authmode;
            s_scan_cache[i].channel = records[i].primary;
            memcpy(s_scan_cache[i].bssid, records[i].bssid, 6);
        }
        s_scan_count = got;
    } else {
        SYS_LOGW(TAG, "scan result read failed: %s", esp_err_to_name(err));
        s_scan_count = 0;
    }
    free(records);

    SYS_LOGI(TAG, "scan done: %u AP(s)", (unsigned)s_scan_count);
}

/**
 * Soft-reset the WiFi driver to recover from wedged PHY/channel/PMKSA state.
 * Must be called with s_op_lock held from wifi_worker (never from esp_timer or
 * sys_evt).
 */
static esp_err_t soft_reset_wifi_locked(const char *ssid, const char *pass)
{
    SYS_LOGW(TAG, "soft-resetting WiFi driver to clear stale radio/PMKSA state");

    state_lock();
    s_suppress_disconnect = true;
    s_associated = false;
    s_has_ip = false;
    s_connecting_in_flight = false;
    state_unlock();

    disarm_connect_timer();
    (void)esp_wifi_disconnect();
    (void)esp_wifi_stop();
    vTaskDelay(pdMS_TO_TICKS(250));

    esp_err_t err = esp_wifi_start();
    if (err != ESP_OK) {
        SYS_LOGE(TAG, "esp_wifi_start failed during soft reset: %s", esp_err_to_name(err));
        state_lock();
        s_suppress_disconnect = false;
        state_unlock();
        return err;
    }

    (void)esp_wifi_set_ps(WIFI_PS_NONE);

    if (ssid[0] != '\0') {
        wifi_config_t cfg;
        build_sta_config(&cfg, ssid, pass);
        err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
        if (err != ESP_OK) {
            SYS_LOGE(TAG, "set_config failed after soft reset: %s", esp_err_to_name(err));
        }
    }
    apply_address_config();

    state_lock();
    s_suppress_disconnect = false;
    state_unlock();

    return err;
}

static void worker_do_scan_start(void)
{
    op_lock();

    state_lock();
    const bool already_scanning = s_scanning;
    const bool in_flight = s_connecting_in_flight;
    const bool associated = s_associated;
    const bool allow_reconn = s_allow_reconnect;
    state_unlock();

    if (already_scanning) {
        op_unlock();
        return;
    }

    esp_err_t err = esp_wifi_scan_start(NULL, false);
    if (err == ESP_ERR_WIFI_STATE && !associated && (in_flight || allow_reconn)) {
        /* A background reconnect attempt is currently scanning channels for its
         * target AP. Pause it briefly so the user's explicit scan succeeds, and
         * resume reconnect immediately when SCAN_DONE arrives. */
        SYS_LOGI(TAG, "pausing background reconnect for scan");
        disarm_connect_timer();
        state_lock();
        s_suppress_disconnect = true;
        s_connecting_in_flight = false;
        s_connect_deferred = allow_reconn;
        state_unlock();

        (void)esp_wifi_disconnect();
        vTaskDelay(pdMS_TO_TICKS(50));

        state_lock();
        s_suppress_disconnect = false;
        state_unlock();

        err = esp_wifi_scan_start(NULL, false);
    }

    if (err == ESP_OK) {
        state_lock();
        s_scanning = true;
        state_unlock();
        SYS_LOGD(TAG, "scan requested");
    } else {
        SYS_LOGW(TAG, "scan start failed: %s", esp_err_to_name(err));
        /* If we paused a reconnect for this scan and scan still failed, resume. */
        state_lock();
        const bool resume = s_connect_deferred && s_allow_reconnect && !s_has_ip;
        s_connect_deferred = false;
        state_unlock();
        if (resume) {
            schedule_reconnect(1000);
        }
    }

    op_unlock();
}

static void worker_do_reconnect(void)
{
    op_lock();

    char ssid[WIFI_MANAGER_SSID_MAX + 1];
    char pass[WIFI_MANAGER_PASS_MAX + 1];

    state_lock();
    const bool allow = s_allow_reconnect;
    const bool has_ip = s_has_ip;
    const bool scanning = s_scanning;
    const bool failed_notified = s_failed_notified;
    const uint32_t attempts = s_reconnect_attempts;
    const uint8_t last_reason = s_last_reason;
    const uint32_t gen = s_conn_gen;
    strlcpy(ssid, s_ssid, sizeof(ssid));
    strlcpy(pass, s_pass, sizeof(pass));
    state_unlock();

    if (!allow || has_ip || ssid[0] == '\0') {
        op_unlock();
        return;
    }

    if (scanning) {
        /* Let the active scan finish; SCAN_DONE will re-trigger reconnect. */
        state_lock();
        s_connect_deferred = true;
        state_unlock();
        SYS_LOGD(TAG, "reconnect deferred until active scan completes");
        /* Safety net in case SCAN_DONE is somehow missed. */
        schedule_reconnect(5000);
        op_unlock();
        return;
    }

    /* Periodically soft-reset the radio after repeated consecutive failures. */
    if (attempts > 0 && (attempts % WIFI_SOFT_RESET_EVERY) == 0) {
        if (soft_reset_wifi_locked(ssid, pass) != ESP_OK) {
            const uint32_t next_ms = compute_reconnect_delay_ms(attempts, last_reason,
                                                                failed_notified);
            schedule_reconnect(next_ms);
            op_unlock();
            return;
        }
    }

    /* Re-check after possible soft-reset delay in case the user disconnected. */
    state_lock();
    const bool aborted = (!s_allow_reconnect || s_has_ip || s_conn_gen != gen);
    state_unlock();
    if (aborted) {
        op_unlock();
        return;
    }

    if (!failed_notified) {
        set_state(WIFI_MGR_CONNECTING);
    }

    SYS_LOGI(TAG, "reconnecting to '%s' (attempt #%lu)",
             ssid, (unsigned long)(attempts + 1));

    apply_address_config();
    const esp_err_t err = esp_wifi_connect();
    if (err == ESP_OK) {
        state_lock();
        s_connecting_in_flight = true;
        s_connect_deferred = false;
        state_unlock();
        arm_connect_timer(WIFI_CONNECT_TIMEOUT_MS);
    } else {
        SYS_LOGW(TAG, "reconnect esp_wifi_connect failed: %s", esp_err_to_name(err));
        state_lock();
        s_connecting_in_flight = false;
        s_reconnect_attempts++;
        const uint32_t next_attempts = s_reconnect_attempts;
        if (err == ESP_ERR_WIFI_STATE && s_scanning) {
            s_connect_deferred = true;
        }
        state_unlock();

        const uint32_t next_ms = compute_reconnect_delay_ms(next_attempts, last_reason,
                                                            failed_notified);
        schedule_reconnect(next_ms);
    }

    op_unlock();
}

static void worker_do_check_stall(void)
{
    op_lock();

    state_lock();
    const bool allow = s_allow_reconnect;
    const bool associated = s_associated;
    const bool has_ip = s_has_ip;
    const bool in_flight = s_connecting_in_flight;
    const bool dhcp_retried = s_dhcp_retried;
    const bool failed_notified = s_failed_notified;
    const uint32_t attempts = s_reconnect_attempts;
    const uint8_t last_reason = s_last_reason;
    const bool is_static = (s_static_ip[0] != '\0');
    state_unlock();

    if (!allow) {
        op_unlock();
        return;
    }

    /* Case 1: Reported connected, but health check found silent L2/L3 loss. */
    if (has_ip) {
        wifi_ap_record_t ap = { 0 };
        const bool link_up = (esp_wifi_sta_get_ap_info(&ap) == ESP_OK);
        const bool ip_up = netif_has_ipv4();
        if (link_up && ip_up) {
            op_unlock();
            return;
        }
        SYS_LOGW(TAG, "silent link loss confirmed (link=%d ip=%d), forcing reconnect",
                 (int)link_up, (int)ip_up);
        state_lock();
        s_has_ip = false;
        s_associated = false;
        s_connecting_in_flight = false;
        strlcpy(s_ip, "0.0.0.0", sizeof(s_ip));
        s_rssi = 0;
        s_reconnect_attempts++;
        state_unlock();

        set_state(WIFI_MGR_CONNECTING);
        bool online = false;
        (void)sys_event_post_to(SYS_EVENT, SYS_EVENT_CONNECTIVITY, &online, sizeof(online));

        if (link_up) {
            /* Trigger normal disconnect -> reconnect chain. */
            if (esp_wifi_disconnect() != ESP_OK) {
                schedule_reconnect(1000);
            }
        } else {
            schedule_reconnect(1000);
        }
        op_unlock();
        return;
    }

    /* Case 2: Associated at L2, but IP/DHCP did not complete in time. */
    if (associated && !has_ip) {
        if (netif_has_ipv4()) {
            /* IP actually arrived just before we acquired the lock. */
            op_unlock();
            return;
        }

        if (!dhcp_retried) {
            state_lock();
            s_dhcp_retried = true;
            state_unlock();

            if (is_static) {
                SYS_LOGW(TAG, "associated without static IP after %d ms, re-applying",
                         WIFI_CONNECT_TIMEOUT_MS);
                apply_address_config();
            } else if (s_netif != NULL) {
                SYS_LOGW(TAG, "associated without DHCP lease after %d ms, restarting DHCP client",
                         WIFI_CONNECT_TIMEOUT_MS);
                (void)esp_netif_dhcpc_stop(s_netif);
                vTaskDelay(pdMS_TO_TICKS(100));
                (void)esp_netif_dhcpc_start(s_netif);
            }
            arm_connect_timer(WIFI_DHCP_RETRY_TIMEOUT_MS);
            op_unlock();
            return;
        }

        SYS_LOGW(TAG, "DHCP/IP still missing after retry, disconnecting to re-associate");
        state_lock();
        s_dhcp_retried = false;
        s_associated = false;
        s_connecting_in_flight = false;
        state_unlock();

        if (esp_wifi_disconnect() != ESP_OK) {
            const uint32_t next_ms = compute_reconnect_delay_ms(attempts, last_reason,
                                                                failed_notified);
            schedule_reconnect(next_ms);
        }
        op_unlock();
        return;
    }

    /* Case 3: esp_wifi_connect() stayed silent past timeout without event. */
    if (in_flight) {
        SYS_LOGW(TAG, "connect attempt timed out after %d ms without driver event",
                 WIFI_CONNECT_TIMEOUT_MS);
        state_lock();
        s_suppress_disconnect = true;
        s_connecting_in_flight = false;
        s_reconnect_attempts++;
        const uint32_t next_attempts = s_reconnect_attempts;
        state_unlock();

        (void)esp_wifi_disconnect();
        vTaskDelay(pdMS_TO_TICKS(50));

        state_lock();
        s_suppress_disconnect = false;
        state_unlock();

        const uint32_t next_ms = compute_reconnect_delay_ms(next_attempts, last_reason,
                                                            failed_notified);
        schedule_reconnect(next_ms);
    }

    op_unlock();
}

static void wifi_worker(void *arg)
{
    (void)arg;

    wifi_cmd_t cmd;
    for (;;) {
        if (xQueueReceive(s_worker_cmd, &cmd, pdMS_TO_TICKS(WIFI_WORKER_IDLE_EXIT_MS)) != pdTRUE) {
            xSemaphoreTake(s_worker_lock, portMAX_DELAY);
            if (xQueueReceive(s_worker_cmd, &cmd, 0) != pdTRUE) {
                s_worker_task = NULL;
                xSemaphoreGive(s_worker_lock);
                vTaskDelete(NULL);
            }
            xSemaphoreGive(s_worker_lock);
        }

        switch (cmd) {
        case WIFI_CMD_SCAN_START:
            worker_do_scan_start();
            break;

        case WIFI_CMD_SCAN_COLLECT: {
            scan_collect();
            /* Released last so a waiter that wakes up sees a filled cache. */
            if (s_scan_done != NULL) {
                xSemaphoreGive(s_scan_done);
            }
            (void)sys_event_post_to(WIFI_MGR_EVENT, WIFI_MGR_EVENT_SCAN_DONE, NULL, 0);

            /* If reconnect was waiting for this scan to finish, kick it now. */
            state_lock();
            const bool run_deferred = s_connect_deferred && s_allow_reconnect && !s_has_ip;
            s_connect_deferred = false;
            state_unlock();
            if (run_deferred) {
                disarm_reconnect_timer();
                worker_do_reconnect();
            }
            break;
        }

        case WIFI_CMD_RECONNECT:
            worker_do_reconnect();
            break;

        case WIFI_CMD_CHECK_STALL:
            worker_do_check_stall();
            break;

        default:
            break;
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Address & connect                                                         */
/* ------------------------------------------------------------------------- */

/**
 * Switch the station to the configured static address (or back to DHCP).
 */
static void apply_address_config(void)
{
    if (s_netif == NULL) {
        return;
    }

    if (s_static_ip[0] == 0) {
        (void)esp_netif_dhcpc_start(s_netif);
        return;
    }

    esp_netif_ip_info_t info = { 0 };
    info.ip.addr = ipaddr_addr(s_static_ip);
    info.gw.addr = ipaddr_addr(s_static_gw[0] ? s_static_gw : "192.168.1.1");
    info.netmask.addr = ipaddr_addr(s_static_mask[0] ? s_static_mask : "255.255.255.0");

    (void)esp_netif_dhcpc_stop(s_netif);
    const esp_err_t err = esp_netif_set_ip_info(s_netif, &info);
    if (err != ESP_OK) {
        SYS_LOGW(TAG, "static address %s refused: %s", s_static_ip, esp_err_to_name(err));
        (void)esp_netif_dhcpc_start(s_netif);
    } else {
        SYS_LOGI(TAG, "static address %s (gw %s, mask %s)", s_static_ip,
                 s_static_gw[0] ? s_static_gw : "192.168.1.1",
                 s_static_mask[0] ? s_static_mask : "255.255.255.0");
    }

    const char *dns_text = s_static_dns[0] ? s_static_dns : (s_static_gw[0] ? s_static_gw : "");
    if (dns_text[0] != 0) {
        const uint32_t parsed = ipaddr_addr(dns_text);
        if (parsed != 0 && parsed != IPADDR_NONE) {
            esp_netif_dns_info_t dns = { 0 };
            dns.ip.type = ESP_IPADDR_TYPE_V4;
            dns.ip.u_addr.ip4.addr = parsed;
            const esp_err_t dns_err = esp_netif_set_dns_info(s_netif, ESP_NETIF_DNS_MAIN, &dns);
            if (dns_err == ESP_OK) {
                SYS_LOGI(TAG, "DNS server %s%s", dns_text,
                         s_static_dns[0] ? "" : " (from the gateway)");
            } else {
                SYS_LOGW(TAG, "DNS server %s refused: %s", dns_text,
                         esp_err_to_name(dns_err));
            }
        }
    } else {
        SYS_LOGW(TAG, "no DNS server known - names will not resolve "
                      "(the clock cannot sync without it)");
    }
}

static esp_err_t connect_with(const char *ssid, const char *password, bool remember)
{
    if (ssid == NULL || ssid[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    if (strlen(ssid) > WIFI_MANAGER_SSID_MAX ||
        (password != NULL && strlen(password) > WIFI_MANAGER_PASS_MAX)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    op_lock();

    disarm_reconnect_timer();
    disarm_connect_timer();

    state_lock();
    const bool was_scanning = s_scanning;
    const bool need_disc = (s_associated || s_has_ip || s_connecting_in_flight);
    s_conn_gen++;
    s_suppress_disconnect = need_disc;
    s_scanning = false;
    s_connect_deferred = false;
    s_associated = false;
    s_has_ip = false;
    s_connecting_in_flight = false;
    s_dhcp_retried = false;
    s_reconnect_attempts = 0;
    s_failed_notified = false;
    s_health_miss = 0;
    s_last_reason = 0;
    strlcpy(s_ssid, ssid, sizeof(s_ssid));
    strlcpy(s_pass, (password != NULL) ? password : "", sizeof(s_pass));
    strlcpy(s_ip, "0.0.0.0", sizeof(s_ip));
    s_rssi = 0;
    s_allow_reconnect = true;
    state_unlock();

    if (was_scanning) {
        (void)esp_wifi_scan_stop();
    }
    if (need_disc) {
        (void)esp_wifi_disconnect();
        vTaskDelay(pdMS_TO_TICKS(50));
    }

    wifi_config_t cfg;
    build_sta_config(&cfg, ssid, password);

    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
    if (err != ESP_OK) {
        state_lock();
        s_suppress_disconnect = false;
        state_unlock();
        op_unlock();
        SYS_LOGE(TAG, "set_config failed: %s", esp_err_to_name(err));
        return err;
    }

    if (remember) {
        (void)wifi_manager_save_config(ssid, password);
    }

    state_lock();
    s_suppress_disconnect = false;
    state_unlock();

    set_state(WIFI_MGR_CONNECTING);
    push_status();
    (void)sys_event_post_to(WIFI_MGR_EVENT, WIFI_MGR_EVENT_CONNECTING, NULL, 0);

    /* Address config must be applied before association. */
    apply_address_config();

    err = esp_wifi_connect();
    if (err == ESP_OK) {
        state_lock();
        s_connecting_in_flight = true;
        state_unlock();
        arm_connect_timer(WIFI_CONNECT_TIMEOUT_MS);
    } else {
        /* esp_wifi_connect() failed synchronously so no DISCONNECTED event will
         * arrive: always schedule a retry so the reconnect chain never stalls. */
        SYS_LOGW(TAG, "connect start failed (%s), scheduling retry", esp_err_to_name(err));
        schedule_reconnect(1000);
    }

    op_unlock();
    return ESP_OK;
}

/* ------------------------------------------------------------------------- */
/* Event handling                                                            */
/* ------------------------------------------------------------------------- */

static void ip_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;

    if (id == IP_EVENT_STA_LOST_IP) {
        SYS_LOGW(TAG, "lost IPv4 address");
        state_lock();
        const bool was_online = s_has_ip;
        const bool allow = s_allow_reconnect;
        s_has_ip = false;
        strlcpy(s_ip, "0.0.0.0", sizeof(s_ip));
        state_unlock();

        if (allow) {
            set_state(WIFI_MGR_CONNECTING);
            push_status();
            /* Give DHCP client a chance to renew; recover automatically if stalled. */
            arm_connect_timer(WIFI_DHCP_RETRY_TIMEOUT_MS);
        } else {
            set_state(WIFI_MGR_DISCONNECTED);
            push_status();
        }

        if (was_online) {
            bool online = false;
            (void)sys_event_post_to(SYS_EVENT, SYS_EVENT_CONNECTIVITY, &online, sizeof(online));
        }
        return;
    }

    if (id != IP_EVENT_STA_GOT_IP) {
        return;
    }

    const ip_event_got_ip_t *evt = (const ip_event_got_ip_t *)data;
    char new_ip[16] = "0.0.0.0";
    snprintf(new_ip, sizeof(new_ip), IPSTR, IP2STR(&evt->ip_info.ip));

    /* Remember the network's gateway, netmask and DNS for static-IP fallback. */
    if (evt->ip_info.gw.addr != 0) {
        char buf[16] = { 0 };
        snprintf(buf, sizeof(buf), IPSTR, IP2STR(&evt->ip_info.gw));
        if (strcmp(buf, s_static_gw) != 0) {
            strlcpy(s_static_gw, buf, sizeof(s_static_gw));
            (void)sys_config_set_str(SYS_KEY_WIFI_GW, s_static_gw);
        }
    }
    if (evt->ip_info.netmask.addr != 0) {
        char buf[16] = { 0 };
        snprintf(buf, sizeof(buf), IPSTR, IP2STR(&evt->ip_info.netmask));
        if (strcmp(buf, s_static_mask) != 0) {
            strlcpy(s_static_mask, buf, sizeof(s_static_mask));
            (void)sys_config_set_str(SYS_KEY_WIFI_MASK, s_static_mask);
        }
    }
    if (s_static_dns[0] == 0) {
        esp_netif_dns_info_t dns_info = { 0 };
        if (esp_netif_get_dns_info(s_netif, ESP_NETIF_DNS_MAIN, &dns_info) == ESP_OK &&
            dns_info.ip.type == ESP_IPADDR_TYPE_V4 &&
            dns_info.ip.u_addr.ip4.addr != 0) {
            char buf[16] = { 0 };
            snprintf(buf, sizeof(buf), IPSTR, IP2STR(&dns_info.ip.u_addr.ip4));
            if (strcmp(buf, s_static_dns) != 0) {
                strlcpy(s_static_dns, buf, sizeof(s_static_dns));
                (void)sys_config_set_str(SYS_KEY_WIFI_DNS, s_static_dns);
                SYS_LOGI(TAG, "DNS server learned: %s", s_static_dns);
            }
        }
    }

    disarm_reconnect_timer();
    disarm_connect_timer();
    update_rssi();

    char ssid_copy[WIFI_MANAGER_SSID_MAX + 1];
    int8_t rssi_copy;
    state_lock();
    strlcpy(s_ip, new_ip, sizeof(s_ip));
    s_associated = true;
    s_has_ip = true;
    s_connecting_in_flight = false;
    s_connect_deferred = false;
    s_dhcp_retried = false;
    s_reconnect_attempts = 0;
    s_failed_notified = false;
    s_health_miss = 0;
    s_last_reason = 0;
    strlcpy(ssid_copy, s_ssid, sizeof(ssid_copy));
    rssi_copy = s_rssi;
    state_unlock();

    set_state(WIFI_MGR_CONNECTED);
    push_status();

    SYS_LOGI(TAG, "got ip %s (ssid '%s', %d dBm)", new_ip, ssid_copy, (int)rssi_copy);

    (void)sys_event_post_to(WIFI_MGR_EVENT, WIFI_MGR_EVENT_GOT_IP, NULL, 0);
    bool online = true;
    (void)sys_event_post_to(SYS_EVENT, SYS_EVENT_CONNECTIVITY, &online, sizeof(online));
    (void)sys_notify("wifi_connected", NULL);
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;

    switch (id) {
    case WIFI_EVENT_SCAN_DONE: {
        state_lock();
        s_scanning = false;
        state_unlock();
        worker_enqueue(WIFI_CMD_SCAN_COLLECT);
        break;
    }

    case WIFI_EVENT_STA_START:
        SYS_LOGD(TAG, "station started");
        break;

    case WIFI_EVENT_STA_CONNECTED:
        /* L2 is associated, but we wait for IP_EVENT_STA_GOT_IP before marking
         * WIFI_MGR_CONNECTED / online=true so HTTP/SNTP/UI never act on 0.0.0.0. */
        state_lock();
        s_associated = true;
        s_connecting_in_flight = false;
        s_dhcp_retried = false;
        state_unlock();

        arm_connect_timer(WIFI_CONNECT_TIMEOUT_MS);
        SYS_LOGI(TAG, "associated with AP, waiting for IP");
        (void)sys_event_post_to(WIFI_MGR_EVENT, WIFI_MGR_EVENT_CONNECTED, NULL, 0);
        break;

    case WIFI_EVENT_STA_DISCONNECTED: {
        const wifi_event_sta_disconnected_t *evt =
            (const wifi_event_sta_disconnected_t *)data;
        const uint8_t reason = evt ? evt->reason : 0;

        state_lock();
        if (s_suppress_disconnect) {
            state_unlock();
            SYS_LOGD(TAG, "ignoring expected disconnect during transition (reason %u: %s)",
                     (unsigned)reason, disconnect_reason_name(reason));
            break;
        }

        const bool was_online = s_has_ip;
        const bool allow = s_allow_reconnect && (CONFIG_TODOHELPER_WIFI_RECONNECT_ATTEMPTS > 0);
        s_last_reason = reason;
        s_associated = false;
        s_has_ip = false;
        s_connecting_in_flight = false;
        s_dhcp_retried = false;
        s_health_miss = 0;
        strlcpy(s_ip, "0.0.0.0", sizeof(s_ip));
        s_rssi = 0;

        uint32_t attempts = 0;
        bool notify_failed = false;
        bool failed_already = s_failed_notified;
        if (allow) {
            s_reconnect_attempts++;
            attempts = s_reconnect_attempts;
            if (!s_failed_notified &&
                attempts >= (uint32_t)CONFIG_TODOHELPER_WIFI_RECONNECT_ATTEMPTS) {
                s_failed_notified = true;
                notify_failed = true;
                failed_already = true;
            }
        }
        state_unlock();

        disarm_connect_timer();

        SYS_LOGW(TAG, "disconnected (reason %u: %s, attempt %lu)",
                 (unsigned)reason, disconnect_reason_name(reason), (unsigned long)attempts);

        if (allow) {
            if (notify_failed) {
                SYS_LOGE(TAG, "fast reconnect exhausted after %lu attempts (last reason %u: %s); "
                              "continuing background backoff",
                         (unsigned long)attempts, (unsigned)reason,
                         disconnect_reason_name(reason));
                set_state(WIFI_MGR_FAILED);
                (void)sys_event_post_to(WIFI_MGR_EVENT, WIFI_MGR_EVENT_FAILED,
                                        &reason, sizeof(reason));
                (void)sys_notify("wifi_failed", NULL);
            } else if (!failed_already) {
                set_state(WIFI_MGR_CONNECTING);
                push_status();
            } else {
                push_status();
            }
        } else {
            set_state(WIFI_MGR_DISCONNECTED);
            push_status();
        }

        (void)sys_event_post_to(WIFI_MGR_EVENT, WIFI_MGR_EVENT_DISCONNECTED,
                                &reason, sizeof(reason));
        if (was_online) {
            bool online = false;
            (void)sys_event_post_to(SYS_EVENT, SYS_EVENT_CONNECTIVITY, &online, sizeof(online));
        }

        if (allow) {
            const uint32_t delay_ms = compute_reconnect_delay_ms(
                (attempts > 0) ? (attempts - 1U) : 0U, reason, failed_already);
            SYS_LOGI(TAG, "scheduling reconnect in %lu ms", (unsigned long)delay_ms);
            schedule_reconnect(delay_ms);
        }
        break;
    }

    default:
        break;
    }
}

/* ------------------------------------------------------------------------- */
/* Public API                                                                */
/* ------------------------------------------------------------------------- */

esp_err_t wifi_manager_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        SYS_LOGE(TAG, "esp_netif_init failed: %s", esp_err_to_name(err));
        return err;
    }

    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        SYS_LOGE(TAG, "event loop create failed: %s", esp_err_to_name(err));
        return err;
    }

    if (s_scan_done == NULL) {
        s_scan_done = xSemaphoreCreateBinary();
        if (s_scan_done == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    if (s_worker_cmd == NULL) {
        s_worker_cmd = xQueueCreate(8, sizeof(wifi_cmd_t));
        if (s_worker_cmd == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    if (s_worker_lock == NULL) {
        s_worker_lock = xSemaphoreCreateMutexStatic(&s_worker_lock_buf);
    }
    if (s_state_lock == NULL) {
        s_state_lock = xSemaphoreCreateMutexStatic(&s_state_lock_buf);
    }
    if (s_op_lock == NULL) {
        s_op_lock = xSemaphoreCreateMutexStatic(&s_op_lock_buf);
    }

    s_netif = esp_netif_create_default_wifi_sta();
    if (s_netif == NULL) {
        SYS_LOGE(TAG, "create default WiFi STA netif failed");
        return ESP_FAIL;
    }
    (void)esp_netif_set_hostname(s_netif, WIFI_MANAGER_HOSTNAME);

    const wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&cfg);
    if (err != ESP_OK) {
        SYS_LOGE(TAG, "esp_wifi_init failed: %s", esp_err_to_name(err));
        return err;
    }

    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                       wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                                       ip_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_LOST_IP,
                                                       ip_event_handler, NULL, NULL));

    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    /* Mains-powered desktop device: keep PHY awake to avoid internal-RAM churn
     * and AP idle drops (re-applied after every driver soft reset as well). */
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));

    if (s_reconnect_timer == NULL) {
        const esp_timer_create_args_t timer_args = {
            .callback = reconnect_timer_cb,
            .arg = NULL,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "wifi_reconn",
        };
        err = esp_timer_create(&timer_args, &s_reconnect_timer);
        if (err != ESP_OK) {
            SYS_LOGW(TAG, "reconnect timer unavailable: %s", esp_err_to_name(err));
            s_reconnect_timer = NULL;
        }
    }

    if (s_connect_timer == NULL) {
        const esp_timer_create_args_t conn_args = {
            .callback = connect_timeout_cb,
            .arg = NULL,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "wifi_connto",
        };
        err = esp_timer_create(&conn_args, &s_connect_timer);
        if (err != ESP_OK) {
            SYS_LOGW(TAG, "connect timeout timer unavailable: %s", esp_err_to_name(err));
            s_connect_timer = NULL;
        }
    }

    (void)sys_config_get_str_or(SYS_KEY_WIFI_IP, s_static_ip, sizeof(s_static_ip), "");
    (void)sys_config_get_str_or(SYS_KEY_WIFI_GW, s_static_gw, sizeof(s_static_gw), "");
    (void)sys_config_get_str_or(SYS_KEY_WIFI_MASK, s_static_mask, sizeof(s_static_mask), "");
    (void)sys_config_get_str_or(SYS_KEY_WIFI_DNS, s_static_dns, sizeof(s_static_dns), "");

    s_initialized = true;
    state_lock();
    s_allow_reconnect = false;
    state_unlock();
    push_status();

    char mac[18] = { 0 };
    (void)wifi_manager_get_mac(mac, sizeof(mac));
    SYS_LOGI(TAG, "ready (hostname '%s', mac %s)", WIFI_MANAGER_HOSTNAME, mac);

    esp_err_t http_err = wifi_manager_register_http();
    if (http_err != ESP_OK) {
        SYS_LOGW(TAG, "HTTP routes unavailable: %s", esp_err_to_name(http_err));
    }

    const esp_timer_create_args_t health_args = {
        .callback = health_timer_cb,
        .arg = NULL,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "wifi_health",
    };
    if (s_health_timer == NULL && esp_timer_create(&health_args, &s_health_timer) == ESP_OK) {
        (void)esp_timer_start_periodic(s_health_timer, WIFI_HEALTH_PERIOD_US);
    }

#if CONFIG_TODOHELPER_WIFI_AUTO_CONNECT
    esp_err_t auto_err = wifi_manager_auto_connect();
    if (auto_err == ESP_ERR_NOT_FOUND) {
        SYS_LOGI(TAG, "no saved network yet");
        if (s_prescan_timer == NULL) {
            const esp_timer_create_args_t prescan_args = {
                .callback = prescan_timer_cb,
                .arg = NULL,
                .dispatch_method = ESP_TIMER_TASK,
                .name = "wifi_prescan",
            };
            if (esp_timer_create(&prescan_args, &s_prescan_timer) == ESP_OK) {
                (void)esp_timer_start_once(s_prescan_timer, 2000 * 1000);
                SYS_LOGI(TAG, "pre-scanning for available networks in 2 s");
            } else {
                SYS_LOGW(TAG, "cannot schedule the pre-scan");
                s_prescan_timer = NULL;
            }
        }
    } else if (auto_err != ESP_OK) {
        SYS_LOGW(TAG, "auto connect not started: %s", esp_err_to_name(auto_err));
    }
#endif

    return ESP_OK;
}

esp_err_t wifi_manager_start_scan(void)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_scan_done != NULL) {
        (void)xSemaphoreTake(s_scan_done, 0);
    }
    worker_enqueue(WIFI_CMD_SCAN_START);
    return ESP_OK;
}

esp_err_t wifi_manager_scan(wifi_ap_info_t *aps, size_t max, size_t *count)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    if (s_scan_done != NULL) {
        (void)xSemaphoreTake(s_scan_done, 0);
    }

    state_lock();
    s_scanning = true;
    state_unlock();

    esp_err_t err = esp_wifi_scan_start(NULL, true);
    if (err != ESP_OK) {
        state_lock();
        s_scanning = false;
        state_unlock();
        SYS_LOGW(TAG, "blocking scan failed: %s", esp_err_to_name(err));
        return err;
    }

    if (s_scan_done != NULL) {
        if (xSemaphoreTake(s_scan_done, pdMS_TO_TICKS(WIFI_BLOCKING_SCAN_TIMEOUT_MS)) != pdTRUE) {
            SYS_LOGW(TAG, "timed out waiting for the scan worker");
            return ESP_ERR_TIMEOUT;
        }
    }

    return wifi_manager_get_scan_result(aps, max, count);
}

esp_err_t wifi_manager_get_scan_result(wifi_ap_info_t *aps, size_t max, size_t *count)
{
    if (count == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    size_t n = s_scan_count;
    if (n > max) {
        n = max;
    }
    if (aps != NULL && n > 0) {
        memcpy(aps, s_scan_cache, n * sizeof(wifi_ap_info_t));
    }
    *count = s_scan_count;
    return ESP_OK;
}

esp_err_t wifi_manager_connect(const char *ssid, const char *password)
{
    return connect_with(ssid, password, true);
}

esp_err_t wifi_manager_reconnect(void)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    char ssid[WIFI_MANAGER_SSID_MAX + 1] = { 0 };
    char pass[WIFI_MANAGER_PASS_MAX + 1] = { 0 };

    state_lock();
    strlcpy(ssid, s_ssid, sizeof(ssid));
    strlcpy(pass, s_pass, sizeof(pass));
    state_unlock();

    if (ssid[0] == '\0') {
        if (!stored_credentials(ssid, sizeof(ssid), pass, sizeof(pass))) {
            return ESP_ERR_NOT_FOUND;
        }
    }

    SYS_LOGI(TAG, "manual reconnect requested for '%s'", ssid);
    const esp_err_t err = connect_with(ssid, pass, false);
    memset(pass, 0, sizeof(pass));
    return err;
}

esp_err_t wifi_manager_disconnect(void)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    op_lock();

    disarm_reconnect_timer();
    disarm_connect_timer();

    state_lock();
    const bool was_online = s_has_ip;
    s_conn_gen++;
    s_allow_reconnect = false;
    s_connect_deferred = false;
    s_connecting_in_flight = false;
    s_associated = false;
    s_has_ip = false;
    s_dhcp_retried = false;
    s_reconnect_attempts = 0;
    s_failed_notified = false;
    s_health_miss = 0;
    strlcpy(s_ip, "0.0.0.0", sizeof(s_ip));
    s_rssi = 0;
    state_unlock();

    esp_err_t err = esp_wifi_disconnect();
    if (err == ESP_ERR_WIFI_NOT_CONNECT) {
        err = ESP_OK;
    }

    set_state(WIFI_MGR_DISCONNECTED);
    push_status();
    if (was_online) {
        bool online = false;
        (void)sys_event_post_to(SYS_EVENT, SYS_EVENT_CONNECTIVITY, &online, sizeof(online));
    }

    op_unlock();
    return err;
}

esp_err_t wifi_manager_get_state(wifi_mgr_state_t *state)
{
    if (state == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    state_lock();
    *state = s_state;
    state_unlock();
    return ESP_OK;
}

esp_err_t wifi_manager_get_ip(char *ip, size_t len)
{
    if (ip == NULL || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_netif != NULL) {
        esp_netif_ip_info_t info = { 0 };
        if (esp_netif_get_ip_info(s_netif, &info) == ESP_OK && info.ip.addr != 0) {
            snprintf(ip, len, IPSTR, IP2STR(&info.ip));
            state_lock();
            strlcpy(s_ip, ip, sizeof(s_ip));
            state_unlock();
            return ESP_OK;
        }
    }
    strlcpy(ip, "0.0.0.0", len);
    return ESP_OK;
}

esp_err_t wifi_manager_get_mac(char *mac, size_t len)
{
    if (mac == NULL || len < 18) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t raw[6] = { 0 };
    if (esp_wifi_get_mac(WIFI_IF_STA, raw) != ESP_OK) {
        strlcpy(mac, "00:00:00:00:00:00", len);
        return ESP_FAIL;
    }
    snprintf(mac, len, "%02X:%02X:%02X:%02X:%02X:%02X",
             raw[0], raw[1], raw[2], raw[3], raw[4], raw[5]);
    return ESP_OK;
}

esp_err_t wifi_manager_get_ssid(char *ssid, size_t len)
{
    if (ssid == NULL || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    state_lock();
    strlcpy(ssid, s_ssid, len);
    state_unlock();
    return ESP_OK;
}

int8_t wifi_manager_get_rssi(void)
{
    update_rssi();
    state_lock();
    const int8_t rssi = s_rssi;
    state_unlock();
    return rssi;
}

esp_err_t wifi_manager_set_static_ip(const char *ip)
{
    if (ip != NULL && ip[0] != 0) {
        const uint32_t parsed = ipaddr_addr(ip);
        if (parsed == 0 || parsed == IPADDR_NONE) {
            SYS_LOGW(TAG, "static address '%s' is not a valid IPv4 address", ip);
            return ESP_ERR_INVALID_ARG;
        }
        strlcpy(s_static_ip, ip, sizeof(s_static_ip));
        (void)sys_config_set_str(SYS_KEY_WIFI_IP, s_static_ip);
        SYS_LOGI(TAG, "static address set to %s", s_static_ip);
    } else {
        s_static_ip[0] = 0;
        (void)sys_config_erase(SYS_KEY_WIFI_IP);
        SYS_LOGI(TAG, "static address cleared (back to DHCP)");
    }

    apply_address_config();
    return ESP_OK;
}

const char *wifi_manager_get_static_ip(void)
{
    return s_static_ip;
}

esp_err_t wifi_manager_set_static_dns(const char *dns)
{
    if (dns != NULL && dns[0] != 0) {
        const uint32_t parsed = ipaddr_addr(dns);
        if (parsed == 0 || parsed == IPADDR_NONE) {
            SYS_LOGW(TAG, "DNS '%s' is not a valid IPv4 address", dns);
            return ESP_ERR_INVALID_ARG;
        }
        strlcpy(s_static_dns, dns, sizeof(s_static_dns));
        (void)sys_config_set_str(SYS_KEY_WIFI_DNS, s_static_dns);
        SYS_LOGI(TAG, "DNS server set to %s", s_static_dns);
    } else {
        s_static_dns[0] = 0;
        (void)sys_config_erase(SYS_KEY_WIFI_DNS);
        SYS_LOGI(TAG, "DNS server cleared (fall back to the gateway)");
    }

    apply_address_config();
    return ESP_OK;
}

const char *wifi_manager_get_static_dns(void)
{
    return s_static_dns;
}

esp_err_t wifi_manager_save_config(const char *ssid, const char *password)
{
    if (ssid == NULL || ssid[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = sys_config_set_str(SYS_KEY_WIFI_SSID, ssid);
    if (err != ESP_OK) {
        return err;
    }
    err = sys_config_set_str(SYS_KEY_WIFI_PASS, (password != NULL) ? password : "");
    if (err != ESP_OK) {
        return err;
    }
    /* Deliberately never logged: requirement 8.8 forbids leaking credentials. */
    SYS_LOGI(TAG, "credentials for '%s' saved", ssid);
    return ESP_OK;
}

esp_err_t wifi_manager_clear_config(void)
{
    (void)sys_config_erase(SYS_KEY_WIFI_SSID);
    (void)sys_config_erase(SYS_KEY_WIFI_PASS);
    state_lock();
    memset(s_pass, 0, sizeof(s_pass));
    state_unlock();
    SYS_LOGI(TAG, "stored credentials cleared");
    return ESP_OK;
}

esp_err_t wifi_manager_auto_connect(void)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    if (!sys_config_get_bool_or(SYS_KEY_WIFI_AUTO, true)) {
        SYS_LOGI(TAG, "auto connect disabled in config");
        return ESP_ERR_INVALID_STATE;
    }

    char ssid[WIFI_MANAGER_SSID_MAX + 1];
    char pass[WIFI_MANAGER_PASS_MAX + 1];
    if (!stored_credentials(ssid, sizeof(ssid), pass, sizeof(pass))) {
        return ESP_ERR_NOT_FOUND;
    }

    SYS_LOGI(TAG, "auto connecting to stored network '%s'", ssid);
    const esp_err_t err = connect_with(ssid, pass, false);
    memset(pass, 0, sizeof(pass));
    return err;
}

bool wifi_manager_is_connected(void)
{
    state_lock();
    const bool ok = (s_state == WIFI_MGR_CONNECTED && s_has_ip);
    state_unlock();
    return ok;
}
