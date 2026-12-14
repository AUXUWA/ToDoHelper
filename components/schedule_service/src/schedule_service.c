/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file schedule_service.c
 * @brief L3 class schedule service (WakeUp-compatible) persisted on pinned LittleFS.
 */

#include "schedule_service.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "cJSON.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "http_router.h"
#include "storage_manager.h"

static const char *TAG = "schedule_service";

ESP_EVENT_DEFINE_BASE(SCHEDULE_EVENT);

#define SCHEDULE_CACHE_NAME     "schedule.json"
#define SCHEDULE_BODY_MAX_BYTES (48 * 1024)
#define SCHEDULE_READ_TIMEOUT_MS 15000

static const schedule_node_t s_default_nodes[SCHEDULE_MAX_NODES] = {
    { 480,  525  }, /* 1:  08:00 - 08:45 */
    { 535,  580  }, /* 2:  08:55 - 09:40 */
    { 600,  645  }, /* 3:  10:00 - 10:45 */
    { 655,  700  }, /* 4:  10:55 - 11:40 */
    { 840,  885  }, /* 5:  14:00 - 14:45 */
    { 895,  940  }, /* 6:  14:55 - 15:40 */
    { 960,  1005 }, /* 7:  16:00 - 16:45 */
    { 1015, 1060 }, /* 8:  16:55 - 17:40 */
    { 1140, 1185 }, /* 9:  19:00 - 19:45 */
    { 1195, 1240 }, /* 10: 19:55 - 20:40 */
    { 1250, 1295 }, /* 11: 20:50 - 21:35 */
    { 1300, 1345 }, /* 12: 21:40 - 22:25 */
    { 1350, 1395 }, /* 13: 22:30 - 23:15 */
    { 1400, 1439 }, /* 14: 23:20 - 23:59 */
};

static EXT_RAM_BSS_ATTR schedule_data_t s_sched;
static SemaphoreHandle_t s_lock;
static uint32_t s_version = 1;
static bool s_initialized;

/* ------------------------------------------------------------------------ */
/* Helpers                                                                   */
/* ------------------------------------------------------------------------ */

static void utf8_trim_incomplete_tail(char *s)
{
    if (s == NULL || s[0] == '\0') {
        return;
    }
    const size_t len = strlen(s);
    size_t pos = len;
    while (pos > 0 && (((unsigned char)s[pos - 1] & 0xC0u) == 0x80u)) {
        pos--;
    }
    if (pos == 0) {
        s[0] = '\0';
        return;
    }
    const unsigned char lead = (unsigned char)s[pos - 1];
    size_t expected = 1;
    if ((lead & 0x80u) == 0x00u) {
        expected = 1;
    } else if ((lead & 0xE0u) == 0xC0u) {
        expected = 2;
    } else if ((lead & 0xF0u) == 0xE0u) {
        expected = 3;
    } else if ((lead & 0xF8u) == 0xF0u) {
        expected = 4;
    } else {
        s[pos - 1] = '\0';
        return;
    }
    if (len - (pos - 1) < expected) {
        s[pos - 1] = '\0';
    }
}

static void safe_copy(char *dst, size_t dst_len, const char *src)
{
    if (dst == NULL || dst_len == 0) {
        return;
    }
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    strlcpy(dst, src, dst_len);
    utf8_trim_incomplete_tail(dst);
}

static void reset_defaults(schedule_data_t *d)
{
    memset(d, 0, sizeof(*d));
    strlcpy(d->term_name, "当前学期", sizeof(d->term_name));
    d->max_week = 20;
    d->node_count = 12;
    d->show_weekend = false;
    memcpy(d->nodes, s_default_nodes, sizeof(s_default_nodes));
    d->item_count = 0;
    d->valid = false;
}

static bool parse_ymd(const char *s, int *out_y, int *out_m, int *out_d)
{
    if (s == NULL || strlen(s) < 10) {
        return false;
    }
    int y = 0, m = 0, d = 0;
    if (sscanf(s, "%d-%d-%d", &y, &m, &d) != 3) {
        return false;
    }
    if (y < 2000 || y > 2099 || m < 1 || m > 12 || d < 1 || d > 31) {
        return false;
    }
    if (out_y) *out_y = y;
    if (out_m) *out_m = m;
    if (out_d) *out_d = d;
    return true;
}

static int64_t days_from_civil(int y, unsigned m, unsigned d)
{
    y -= (m <= 2) ? 1 : 0;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - (int)(era * 400));
    const unsigned doy = (153u * (m + (m > 2 ? (unsigned)-3 : 9u)) + 2u) / 5u + d - 1u;
    const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

static uint16_t parse_time_val(const cJSON *j)
{
    if (j == NULL) {
        return 0;
    }
    if (cJSON_IsNumber(j)) {
        const int v = j->valueint;
        if (v > 0 && v < 1440) {
            return (uint16_t)v;
        }
        return 0;
    }
    if (cJSON_IsString(j) && j->valuestring != NULL && j->valuestring[0] != '\0') {
        int hh = -1, mm = -1;
        if (sscanf(j->valuestring, "%d:%d", &hh, &mm) == 2 &&
            hh >= 0 && hh <= 23 && mm >= 0 && mm <= 59) {
            const int total = hh * 60 + mm;
            if (total > 0 && total < 1440) {
                return (uint16_t)total;
            }
        }
    }
    return 0;
}

static void fmt_hm(uint16_t mins, char *out, size_t out_len)
{
    if (out == NULL || out_len == 0) {
        return;
    }
    if (mins == 0 || mins >= 1440) {
        out[0] = '\0';
        return;
    }
    snprintf(out, out_len, "%02u:%02u", (unsigned)(mins / 60u), (unsigned)(mins % 60u));
}

static void sanitize_schedule(schedule_data_t *d)
{
    utf8_trim_incomplete_tail(d->term_name);
    if (d->term_name[0] == '\0') {
        strlcpy(d->term_name, "当前学期", sizeof(d->term_name));
    }

    int y = 0, m = 0, day = 0;
    if (parse_ymd(d->start_date, &y, &m, &day)) {
        snprintf(d->start_date, sizeof(d->start_date), "%04d-%02d-%02d", y, m, day);
    } else {
        d->start_date[0] = '\0';
    }

    if (d->max_week < 1) {
        d->max_week = 20;
    } else if (d->max_week > 30) {
        d->max_week = 30;
    }

    if (d->node_count < 1 || d->node_count > SCHEDULE_MAX_NODES) {
        d->node_count = 12;
    }

    for (uint8_t i = 0; i < SCHEDULE_MAX_NODES; i++) {
        if (d->nodes[i].start_min == 0 || d->nodes[i].end_min == 0 ||
            d->nodes[i].end_min <= d->nodes[i].start_min ||
            d->nodes[i].end_min >= 1440) {
            d->nodes[i] = s_default_nodes[i];
        }
    }

    if (d->item_count > SCHEDULE_MAX_ITEMS) {
        d->item_count = SCHEDULE_MAX_ITEMS;
    }

    uint16_t write_idx = 0;
    for (uint16_t i = 0; i < d->item_count; i++) {
        schedule_item_t it = d->items[i];
        utf8_trim_incomplete_tail(it.name);
        utf8_trim_incomplete_tail(it.room);
        utf8_trim_incomplete_tail(it.teacher);
        if (it.name[0] == '\0' || it.day < 1 || it.day > 7) {
            continue;
        }
        if (it.start_node < 1) {
            it.start_node = 1;
        }
        if (it.start_node > SCHEDULE_MAX_NODES) {
            it.start_node = SCHEDULE_MAX_NODES;
        }
        if (it.step < 1) {
            it.step = 1;
        }
        if (it.step > 6) {
            it.step = 6;
        }
        if ((int)it.start_node + (int)it.step - 1 > SCHEDULE_MAX_NODES) {
            it.step = (uint8_t)(SCHEDULE_MAX_NODES - it.start_node + 1);
        }
        if (it.start_week < 1) {
            it.start_week = 1;
        }
        if (it.start_week > 30) {
            it.start_week = 30;
        }
        if (it.end_week < it.start_week) {
            it.end_week = it.start_week;
        }
        if (it.end_week > 30) {
            it.end_week = 30;
        }
        if (it.week_type > 2) {
            it.week_type = 0;
        }
        it.color_idx = (uint8_t)(it.color_idx % 8u);
        if (it.id == 0) {
            it.id = (uint16_t)(write_idx + 1u);
        }
        if (it.custom_start_min > 0 && it.custom_end_min > 0 &&
            it.custom_end_min <= it.custom_start_min) {
            it.custom_start_min = 0;
            it.custom_end_min = 0;
        }
        d->items[write_idx++] = it;
    }
    d->item_count = write_idx;
    d->valid = (d->item_count > 0);
}

static esp_err_t parse_schedule_json(const char *json_str, schedule_data_t *out)
{
    if (json_str == NULL || out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    cJSON *root = sys_json_parse(json_str, 16);
    if (root == NULL) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return ESP_ERR_INVALID_ARG;
    }

    reset_defaults(out);

    const cJSON *j_term = cJSON_GetObjectItemCaseSensitive(root, "term_name");
    if (cJSON_IsString(j_term) && j_term->valuestring != NULL) {
        safe_copy(out->term_name, sizeof(out->term_name), j_term->valuestring);
    }

    const cJSON *j_start = cJSON_GetObjectItemCaseSensitive(root, "start_date");
    if (cJSON_IsString(j_start) && j_start->valuestring != NULL) {
        safe_copy(out->start_date, sizeof(out->start_date), j_start->valuestring);
    }

    const cJSON *j_maxw = cJSON_GetObjectItemCaseSensitive(root, "max_week");
    if (cJSON_IsNumber(j_maxw) && j_maxw->valueint > 0) {
        out->max_week = (uint8_t)j_maxw->valueint;
    }

    const cJSON *j_nc = cJSON_GetObjectItemCaseSensitive(root, "node_count");
    if (cJSON_IsNumber(j_nc) && j_nc->valueint > 0) {
        out->node_count = (uint8_t)j_nc->valueint;
    }

    const cJSON *j_wknd = cJSON_GetObjectItemCaseSensitive(root, "show_weekend");
    if (cJSON_IsBool(j_wknd)) {
        out->show_weekend = cJSON_IsTrue(j_wknd);
    }

    const cJSON *j_nodes = cJSON_GetObjectItemCaseSensitive(root, "nodes");
    if (cJSON_IsArray(j_nodes)) {
        int max_seen = 0;
        const cJSON *el = NULL;
        cJSON_ArrayForEach(el, j_nodes) {
            if (!cJSON_IsObject(el)) {
                continue;
            }
            const cJSON *j_n = cJSON_GetObjectItemCaseSensitive(el, "node");
            const int node_num = cJSON_IsNumber(j_n) ? j_n->valueint : 0;
            if (node_num < 1 || node_num > SCHEDULE_MAX_NODES) {
                continue;
            }
            const uint16_t sm = parse_time_val(cJSON_GetObjectItemCaseSensitive(el, "start"));
            const uint16_t em = parse_time_val(cJSON_GetObjectItemCaseSensitive(el, "end"));
            if (sm > 0 && em > sm) {
                out->nodes[node_num - 1].start_min = sm;
                out->nodes[node_num - 1].end_min = em;
                if (node_num > max_seen) {
                    max_seen = node_num;
                }
            }
        }
        if (max_seen > 0 && !cJSON_IsNumber(j_nc)) {
            out->node_count = (uint8_t)max_seen;
        }
    }

    const cJSON *j_items = cJSON_GetObjectItemCaseSensitive(root, "items");
    if (cJSON_IsArray(j_items)) {
        const cJSON *el = NULL;
        cJSON_ArrayForEach(el, j_items) {
            if (out->item_count >= SCHEDULE_MAX_ITEMS) {
                break;
            }
            if (!cJSON_IsObject(el)) {
                continue;
            }
            schedule_item_t it;
            memset(&it, 0, sizeof(it));

            const cJSON *j_id = cJSON_GetObjectItemCaseSensitive(el, "id");
            if (cJSON_IsNumber(j_id) && j_id->valueint > 0) {
                it.id = (uint16_t)j_id->valueint;
            }
            const cJSON *j_name = cJSON_GetObjectItemCaseSensitive(el, "name");
            if (!cJSON_IsString(j_name) || j_name->valuestring == NULL ||
                j_name->valuestring[0] == '\0') {
                continue;
            }
            safe_copy(it.name, sizeof(it.name), j_name->valuestring);

            const cJSON *j_room = cJSON_GetObjectItemCaseSensitive(el, "room");
            if (cJSON_IsString(j_room) && j_room->valuestring != NULL) {
                safe_copy(it.room, sizeof(it.room), j_room->valuestring);
            }
            const cJSON *j_teacher = cJSON_GetObjectItemCaseSensitive(el, "teacher");
            if (cJSON_IsString(j_teacher) && j_teacher->valuestring != NULL) {
                safe_copy(it.teacher, sizeof(it.teacher), j_teacher->valuestring);
            }

            const cJSON *j_day = cJSON_GetObjectItemCaseSensitive(el, "day");
            if (!cJSON_IsNumber(j_day) || j_day->valueint < 1 || j_day->valueint > 7) {
                continue;
            }
            it.day = (uint8_t)j_day->valueint;

            const cJSON *j_sn = cJSON_GetObjectItemCaseSensitive(el, "start_node");
            it.start_node = (cJSON_IsNumber(j_sn) && j_sn->valueint > 0)
                                ? (uint8_t)j_sn->valueint : 1;

            const cJSON *j_step = cJSON_GetObjectItemCaseSensitive(el, "step");
            it.step = (cJSON_IsNumber(j_step) && j_step->valueint > 0)
                          ? (uint8_t)j_step->valueint : 2;

            const cJSON *j_sw = cJSON_GetObjectItemCaseSensitive(el, "start_week");
            it.start_week = (cJSON_IsNumber(j_sw) && j_sw->valueint > 0)
                                ? (uint8_t)j_sw->valueint : 1;

            const cJSON *j_ew = cJSON_GetObjectItemCaseSensitive(el, "end_week");
            it.end_week = (cJSON_IsNumber(j_ew) && j_ew->valueint > 0)
                              ? (uint8_t)j_ew->valueint : out->max_week;

            const cJSON *j_wt = cJSON_GetObjectItemCaseSensitive(el, "week_type");
            it.week_type = (cJSON_IsNumber(j_wt) && j_wt->valueint >= 0 && j_wt->valueint <= 2)
                               ? (uint8_t)j_wt->valueint : 0;

            const cJSON *j_col = cJSON_GetObjectItemCaseSensitive(el, "color_idx");
            it.color_idx = (cJSON_IsNumber(j_col) && j_col->valueint >= 0)
                               ? (uint8_t)(j_col->valueint % 8)
                               : (uint8_t)(out->item_count % 8);

            it.custom_start_min = parse_time_val(cJSON_GetObjectItemCaseSensitive(el, "custom_start"));
            it.custom_end_min = parse_time_val(cJSON_GetObjectItemCaseSensitive(el, "custom_end"));

            out->items[out->item_count++] = it;
        }
    }

    cJSON_Delete(root);
    sanitize_schedule(out);
    return ESP_OK;
}

static char *serialize_schedule_json(const schedule_data_t *d, int cur_week, uint32_t ver)
{
    cJSON *root = cJSON_CreateObject();
    if (root == NULL) {
        return NULL;
    }

    cJSON_AddStringToObject(root, "term_name", d->term_name);
    cJSON_AddStringToObject(root, "start_date", d->start_date);
    cJSON_AddNumberToObject(root, "max_week", d->max_week);
    cJSON_AddNumberToObject(root, "node_count", d->node_count);
    cJSON_AddBoolToObject(root, "show_weekend", d->show_weekend);
    cJSON_AddNumberToObject(root, "current_week", cur_week);
    cJSON_AddNumberToObject(root, "version", (double)ver);
    cJSON_AddBoolToObject(root, "valid", d->valid);

    cJSON *j_nodes = cJSON_AddArrayToObject(root, "nodes");
    if (j_nodes != NULL) {
        char sbuf[8], ebuf[8];
        for (uint8_t i = 0; i < d->node_count && i < SCHEDULE_MAX_NODES; i++) {
            cJSON *obj = cJSON_CreateObject();
            if (obj == NULL) {
                continue;
            }
            fmt_hm(d->nodes[i].start_min, sbuf, sizeof(sbuf));
            fmt_hm(d->nodes[i].end_min, ebuf, sizeof(ebuf));
            cJSON_AddNumberToObject(obj, "node", i + 1);
            cJSON_AddStringToObject(obj, "start", sbuf);
            cJSON_AddStringToObject(obj, "end", ebuf);
            cJSON_AddItemToArray(j_nodes, obj);
        }
    }

    cJSON *j_items = cJSON_AddArrayToObject(root, "items");
    if (j_items != NULL) {
        char csbuf[8], cebuf[8];
        for (uint16_t i = 0; i < d->item_count && i < SCHEDULE_MAX_ITEMS; i++) {
            const schedule_item_t *it = &d->items[i];
            cJSON *obj = cJSON_CreateObject();
            if (obj == NULL) {
                continue;
            }
            cJSON_AddNumberToObject(obj, "id", it->id);
            cJSON_AddStringToObject(obj, "name", it->name);
            cJSON_AddStringToObject(obj, "room", it->room);
            cJSON_AddStringToObject(obj, "teacher", it->teacher);
            cJSON_AddNumberToObject(obj, "day", it->day);
            cJSON_AddNumberToObject(obj, "start_node", it->start_node);
            cJSON_AddNumberToObject(obj, "step", it->step);
            cJSON_AddNumberToObject(obj, "start_week", it->start_week);
            cJSON_AddNumberToObject(obj, "end_week", it->end_week);
            cJSON_AddNumberToObject(obj, "week_type", it->week_type);
            cJSON_AddNumberToObject(obj, "color_idx", it->color_idx);
            fmt_hm(it->custom_start_min, csbuf, sizeof(csbuf));
            fmt_hm(it->custom_end_min, cebuf, sizeof(cebuf));
            cJSON_AddStringToObject(obj, "custom_start", csbuf);
            cJSON_AddStringToObject(obj, "custom_end", cebuf);
            cJSON_AddItemToArray(j_items, obj);
        }
    }

    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return out;
}

static esp_err_t persist_schedule(const schedule_data_t *d, int cur_week, uint32_t ver)
{
    char *json = serialize_schedule_json(d, cur_week, ver);
    if (json == NULL) {
        return ESP_ERR_NO_MEM;
    }
    const esp_err_t err = storage_write_cache_pinned(SCHEDULE_CACHE_NAME, json, strlen(json));
    cJSON_free(json);
    return err;
}

static int calc_week_for_date(const schedule_data_t *d, const struct tm *now)
{
    if (d == NULL || now == NULL || d->start_date[0] == '\0') {
        return 0;
    }
    int sy = 0, sm = 0, sd = 0;
    if (!parse_ymd(d->start_date, &sy, &sm, &sd)) {
        return 0;
    }
    const int ny = now->tm_year + 1900;
    const int nm = now->tm_mon + 1;
    const int nd = now->tm_mday;
    if (ny < 2000 || nm < 1 || nm > 12 || nd < 1 || nd > 31) {
        return 0;
    }
    const int64_t diff = days_from_civil(ny, (unsigned)nm, (unsigned)nd) -
                         days_from_civil(sy, (unsigned)sm, (unsigned)sd);
    if (diff < 0) {
        return 0;
    }
    return (int)(diff / 7) + 1;
}

/* ------------------------------------------------------------------------ */
/* Public API                                                                */
/* ------------------------------------------------------------------------ */

int schedule_current_week(void)
{
    if (!sys_time_synced()) {
        return 0;
    }
    const time_t now_ts = (time_t)sys_time_ts();
    struct tm lt;
    if (localtime_r(&now_ts, &lt) == NULL) {
        return 0;
    }

    char start_copy[12] = "";
    if (s_lock != NULL && xSemaphoreTake(s_lock, pdMS_TO_TICKS(1000)) == pdTRUE) {
        strlcpy(start_copy, s_sched.start_date, sizeof(start_copy));
        xSemaphoreGive(s_lock);
    } else {
        strlcpy(start_copy, s_sched.start_date, sizeof(start_copy));
    }

    if (start_copy[0] == '\0') {
        return 0;
    }
    int sy = 0, sm = 0, sd = 0;
    if (!parse_ymd(start_copy, &sy, &sm, &sd)) {
        return 0;
    }
    const int64_t diff = days_from_civil(lt.tm_year + 1900, (unsigned)(lt.tm_mon + 1),
                                         (unsigned)lt.tm_mday) -
                         days_from_civil(sy, (unsigned)sm, (unsigned)sd);
    if (diff < 0) {
        return 0;
    }
    return (int)(diff / 7) + 1;
}

bool schedule_item_active_in_week(const schedule_item_t *it, int week)
{
    if (it == NULL || week <= 0) {
        return false;
    }
    if (week < (int)it->start_week || week > (int)it->end_week) {
        return false;
    }
    if (it->week_type == 1) {
        return (week % 2) == 1;
    }
    if (it->week_type == 2) {
        return (week % 2) == 0;
    }
    return true;
}

void schedule_item_time_range(const schedule_data_t *d, const schedule_item_t *it,
                              uint16_t *out_start, uint16_t *out_end)
{
    uint16_t sm = 0, em = 0;
    if (it != NULL) {
        if (it->custom_start_min > 0 && it->custom_end_min > it->custom_start_min) {
            sm = it->custom_start_min;
            em = it->custom_end_min;
        } else if (d != NULL) {
            const uint8_t snode = (it->start_node >= 1 && it->start_node <= SCHEDULE_MAX_NODES)
                                      ? it->start_node : 1;
            uint8_t enode = (uint8_t)(snode + (it->step > 0 ? it->step : 1) - 1);
            if (enode > SCHEDULE_MAX_NODES) {
                enode = SCHEDULE_MAX_NODES;
            }
            sm = d->nodes[snode - 1].start_min;
            em = d->nodes[enode - 1].end_min;
        }
    }
    if (out_start) *out_start = sm;
    if (out_end) *out_end = em;
}

esp_err_t schedule_get(schedule_data_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_lock == NULL) {
        reset_defaults(out);
        return ESP_ERR_INVALID_STATE;
    }
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(1000)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    memcpy(out, &s_sched, sizeof(*out));
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

esp_err_t schedule_replace(const schedule_data_t *in)
{
    if (in == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_initialized || s_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    schedule_data_t *copy = heap_caps_malloc_prefer(sizeof(schedule_data_t), 2,
                                                    MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (copy == NULL) {
        return ESP_ERR_NO_MEM;
    }
    memcpy(copy, in, sizeof(*copy));
    sanitize_schedule(copy);

    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(2000)) != pdTRUE) {
        heap_caps_free(copy);
        return ESP_ERR_TIMEOUT;
    }
    memcpy(&s_sched, copy, sizeof(s_sched));
    s_version++;
    const uint32_t ver = s_version;
    xSemaphoreGive(s_lock);

    const int cur_week = schedule_current_week();
    const esp_err_t perr = persist_schedule(copy, cur_week, ver);
    heap_caps_free(copy);

    if (perr != ESP_OK) {
        SYS_LOGW(TAG, "persist schedule failed: %s", esp_err_to_name(perr));
    }

    (void)sys_event_post_to(SCHEDULE_EVENT, SCHEDULE_EVENT_CHANGED, NULL, 0);
    (void)sys_notify("schedule_changed", NULL);
    return ESP_OK;
}

esp_err_t schedule_clear(void)
{
    if (!s_initialized || s_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    schedule_data_t *copy = heap_caps_malloc_prefer(sizeof(schedule_data_t), 2,
                                                    MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (copy == NULL) {
        return ESP_ERR_NO_MEM;
    }

    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(2000)) != pdTRUE) {
        heap_caps_free(copy);
        return ESP_ERR_TIMEOUT;
    }
    s_sched.item_count = 0;
    s_sched.valid = false;
    s_version++;
    const uint32_t ver = s_version;
    memcpy(copy, &s_sched, sizeof(*copy));
    xSemaphoreGive(s_lock);

    const int cur_week = schedule_current_week();
    (void)persist_schedule(copy, cur_week, ver);
    heap_caps_free(copy);

    (void)sys_event_post_to(SCHEDULE_EVENT, SCHEDULE_EVENT_CHANGED, NULL, 0);
    (void)sys_notify("schedule_changed", NULL);
    return ESP_OK;
}

esp_err_t schedule_get_today_summary(schedule_today_summary_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    out->version = s_version;

    if (!s_initialized || s_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    if (!sys_time_synced()) {
        return ESP_OK;
    }
    const time_t now_ts = (time_t)sys_time_ts();
    struct tm lt;
    if (localtime_r(&now_ts, &lt) == NULL) {
        return ESP_OK;
    }

    schedule_data_t *snap = heap_caps_malloc_prefer(sizeof(schedule_data_t), 2,
                                                    MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (snap == NULL) {
        return ESP_ERR_NO_MEM;
    }
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(500)) != pdTRUE) {
        heap_caps_free(snap);
        return ESP_ERR_TIMEOUT;
    }
    memcpy(snap, &s_sched, sizeof(*snap));
    out->version = s_version;
    xSemaphoreGive(s_lock);

    const int cur_week = calc_week_for_date(snap, &lt);
    out->current_week = cur_week;
    if (!snap->valid || cur_week <= 0 || cur_week > (int)snap->max_week) {
        heap_caps_free(snap);
        return ESP_OK;
    }

    const uint8_t today_wday = (lt.tm_wday == 0) ? 7u : (uint8_t)lt.tm_wday;
    const uint16_t now_min = (uint16_t)(lt.tm_hour * 60 + lt.tm_min);

    uint16_t best_cur_end = UINT16_MAX;
    uint16_t best_next_start = UINT16_MAX;

    for (uint16_t i = 0; i < snap->item_count && i < SCHEDULE_MAX_ITEMS; i++) {
        const schedule_item_t *it = &snap->items[i];
        if (it->day != today_wday || !schedule_item_active_in_week(it, cur_week)) {
            continue;
        }
        out->today_count++;
        uint16_t sm = 0, em = 0;
        schedule_item_time_range(snap, it, &sm, &em);
        if (sm == 0 && em == 0) {
            continue;
        }
        if (now_min >= sm && now_min < em) {
            if (!out->has_current || em < best_cur_end) {
                out->has_current = true;
                best_cur_end = em;
                out->current_end_min = em;
                safe_copy(out->current_name, sizeof(out->current_name), it->name);
                safe_copy(out->current_room, sizeof(out->current_room), it->room);
            }
        } else if (sm > now_min) {
            if (!out->has_next || sm < best_next_start) {
                out->has_next = true;
                best_next_start = sm;
                out->next_start_min = sm;
                safe_copy(out->next_name, sizeof(out->next_name), it->name);
                safe_copy(out->next_room, sizeof(out->next_room), it->room);
            }
        }
    }

    heap_caps_free(snap);
    return ESP_OK;
}

uint32_t schedule_version(void)
{
    return s_version;
}

bool schedule_get_show_weekend(void)
{
    if (!s_initialized || s_lock == NULL) {
        return s_sched.show_weekend;
    }
    bool show = false;
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(500)) == pdTRUE) {
        show = s_sched.show_weekend;
        xSemaphoreGive(s_lock);
    } else {
        show = s_sched.show_weekend;
    }
    return show;
}

esp_err_t schedule_set_show_weekend(bool show)
{
    if (!s_initialized || s_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    schedule_data_t *copy = heap_caps_malloc_prefer(sizeof(schedule_data_t), 2,
                                                    MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (copy == NULL) {
        return ESP_ERR_NO_MEM;
    }
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(2000)) != pdTRUE) {
        heap_caps_free(copy);
        return ESP_ERR_TIMEOUT;
    }
    s_sched.show_weekend = show;
    s_version++;
    const uint32_t ver = s_version;
    memcpy(copy, &s_sched, sizeof(*copy));
    xSemaphoreGive(s_lock);

    const int cur_week = schedule_current_week();
    const esp_err_t perr = persist_schedule(copy, cur_week, ver);
    heap_caps_free(copy);
    if (perr != ESP_OK) {
        SYS_LOGW(TAG, "persist show_weekend failed: %s", esp_err_to_name(perr));
    }

    (void)sys_event_post_to(SCHEDULE_EVENT, SCHEDULE_EVENT_CHANGED, NULL, 0);
    (void)sys_notify("schedule_changed", NULL);
    return ESP_OK;
}

/* ------------------------------------------------------------------------ */
/* HTTP Handlers                                                             */
/* ------------------------------------------------------------------------ */

static esp_err_t read_body_psram(httpd_req_t *req, size_t max_bytes, char **out, size_t *out_len)
{
    if (req == NULL || out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *out = NULL;
    if (out_len) *out_len = 0;

    const size_t total = req->content_len;
    if (total == 0) {
        return ESP_ERR_NOT_FOUND;
    }
    if (total > max_bytes) {
        return ESP_ERR_INVALID_SIZE;
    }

    char *buf = heap_caps_malloc_prefer(total + 1, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (buf == NULL) {
        return ESP_ERR_NO_MEM;
    }

    const int64_t start_ms = sys_time_ms();
    size_t received = 0;
    while (received < total) {
        if (sys_time_ms() - start_ms > SCHEDULE_READ_TIMEOUT_MS) {
            heap_caps_free(buf);
            return ESP_ERR_TIMEOUT;
        }
        const int r = httpd_req_recv(req, buf + received, total - received);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (r <= 0) {
            heap_caps_free(buf);
            return ESP_FAIL;
        }
        received += (size_t)r;
    }
    buf[received] = '\0';
    *out = buf;
    if (out_len) *out_len = received;
    return ESP_OK;
}

static esp_err_t schedule_get_handler(httpd_req_t *req)
{
    if (!s_initialized) {
        return http_reply_unavailable(req, "schedule service not ready");
    }
    schedule_data_t *snap = heap_caps_malloc_prefer(sizeof(schedule_data_t), 2,
                                                    MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (snap == NULL) {
        return http_reply_esp_error(req, ESP_ERR_NO_MEM, "get schedule");
    }
    const esp_err_t err = schedule_get(snap);
    if (err != ESP_OK) {
        heap_caps_free(snap);
        return http_reply_esp_error(req, err, "get schedule");
    }

    const int cur_week = schedule_current_week();
    const uint32_t ver = schedule_version();
    char *json = serialize_schedule_json(snap, cur_week, ver);
    heap_caps_free(snap);
    if (json == NULL) {
        return http_reply_esp_error(req, ESP_ERR_NO_MEM, "serialize schedule");
    }
    const esp_err_t rerr = http_reply_ok(req, json);
    cJSON_free(json);
    return rerr;
}

static esp_err_t schedule_put_handler(httpd_req_t *req)
{
    if (!s_initialized) {
        return http_reply_unavailable(req, "schedule service not ready");
    }

    char *body = NULL;
    size_t body_len = 0;
    const esp_err_t rerr = read_body_psram(req, SCHEDULE_BODY_MAX_BYTES, &body, &body_len);
    if (rerr == ESP_ERR_NOT_FOUND) {
        return http_reply_bad_request(req, "missing body");
    }
    if (rerr == ESP_ERR_INVALID_SIZE) {
        return http_reply_err(req, 413, "schedule body too large (max 48 KB)");
    }
    if (rerr != ESP_OK) {
        return http_reply_esp_error(req, rerr, "read schedule body");
    }

    schedule_data_t *parsed = heap_caps_malloc_prefer(sizeof(schedule_data_t), 2,
                                                      MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (parsed == NULL) {
        heap_caps_free(body);
        return http_reply_esp_error(req, ESP_ERR_NO_MEM, "alloc schedule");
    }

    const esp_err_t perr = parse_schedule_json(body, parsed);
    heap_caps_free(body);
    if (perr != ESP_OK) {
        heap_caps_free(parsed);
        return http_reply_bad_request(req, "invalid schedule json");
    }

    const esp_err_t serr = schedule_replace(parsed);
    heap_caps_free(parsed);
    if (serr != ESP_OK) {
        return http_reply_esp_error(req, serr, "save schedule");
    }

    return schedule_get_handler(req);
}

static esp_err_t schedule_delete_handler(httpd_req_t *req)
{
    if (!s_initialized) {
        return http_reply_unavailable(req, "schedule service not ready");
    }
    const esp_err_t err = schedule_clear();
    if (err != ESP_OK) {
        return http_reply_esp_error(req, err, "clear schedule");
    }
    return http_reply_ok(req, "{\"cleared\":true}");
}

/* ------------------------------------------------------------------------ */
/* Init                                                                      */
/* ------------------------------------------------------------------------ */

esp_err_t schedule_service_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    s_lock = xSemaphoreCreateMutex();
    if (s_lock == NULL) {
        return ESP_ERR_NO_MEM;
    }

    reset_defaults(&s_sched);

    char *cached = NULL;
    size_t cached_len = 0;
    if (storage_read_cache_pinned(SCHEDULE_CACHE_NAME, &cached, &cached_len) == ESP_OK &&
        cached != NULL) {
        schedule_data_t *loaded = heap_caps_malloc_prefer(sizeof(schedule_data_t), 2,
                                                          MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
        if (loaded != NULL) {
            if (parse_schedule_json(cached, loaded) == ESP_OK) {
                memcpy(&s_sched, loaded, sizeof(s_sched));
                SYS_LOGI(TAG, "loaded schedule cache: %u items (%s)",
                         (unsigned)s_sched.item_count, s_sched.term_name);
            } else {
                SYS_LOGW(TAG, "corrupt schedule.json cache ignored");
            }
            heap_caps_free(loaded);
        }
        free(cached);
    }

    static const struct {
        const char *path;
        httpd_method_t method;
        http_route_handler_t handler;
    } routes[] = {
        { "/api/v1/schedule", HTTP_GET,    schedule_get_handler },
        { "/api/v1/schedule", HTTP_PUT,    schedule_put_handler },
        { "/api/v1/schedule", HTTP_DELETE, schedule_delete_handler },
    };

    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
        const esp_err_t herr = http_router_register(routes[i].path, routes[i].method,
                                                    routes[i].handler);
        if (herr != ESP_OK) {
            SYS_LOGW(TAG, "register route %s failed: %s", routes[i].path, esp_err_to_name(herr));
        }
    }

    s_initialized = true;
    return ESP_OK;
}
