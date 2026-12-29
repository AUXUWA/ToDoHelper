/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "site_service.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_attr.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_jpeg_dec.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "png.h"

#include "http_router.h"
#include "storage_manager.h"
#include "sys_net.h"

static const char *TAG = "site";

ESP_EVENT_DEFINE_BASE(SITE_EVENT);

/* L3 -> L3 dependency is forbidden: subscribe via extern event base like weather_service. */
extern esp_event_base_t const WIFI_MGR_EVENT;

#define SITE_GH_CACHE_FILE      "site_github.json"
#define SITE_BLOG_CACHE_FILE    "site_blog.json"
#define SITE_AVATAR_CACHE_FILE  "cache/site_avatar.rgb565"
#define SITE_AVATAR_CACHE_NAME  "site_avatar.rgb565"
#define SITE_AVATAR_HDR_MAGIC   "THAV"
#define SITE_AVATAR_MAX_BYTES   (32 * 1024)
#define SITE_AVATAR_MAX_SRC_DIM 512
#define SITE_AVATAR_REFRESH_S   86400
#define SITE_TASK_STACK         12288
#define SITE_TASK_PRIO          4
#define SITE_HTTP_TIMEOUT_MS    12000
#define SITE_MAX_HTTP_BODY      (64 * 1024)
#define SITE_SNTP_WAIT_MAX_S    45

/* ------------------------------------------------------------------------ */
/* State (large payloads live in PSRAM BSS)                                  */
/* ------------------------------------------------------------------------ */

static EXT_RAM_BSS_ATTR site_github_data_t s_gh;
static EXT_RAM_BSS_ATTR site_blog_data_t s_blog;
static EXT_RAM_BSS_ATTR uint8_t s_avatar_rgb565[SITE_AVATAR_BYTES];
static char s_base_url[128] = SITE_DEFAULT_BASE_URL;

static StaticSemaphore_t s_lock_buf;
static SemaphoreHandle_t s_lock;
static TaskHandle_t s_worker_task;
static esp_timer_handle_t s_timer;

static bool s_initialized;
static bool s_refreshing;
static bool s_awaiting_ip;
static bool s_had_ip;
static bool s_refreshed_once;
static bool s_avatar_valid;
static int64_t s_avatar_ts;
static uint32_t s_version;

/* ------------------------------------------------------------------------ */
/* Helpers                                                                   */
/* ------------------------------------------------------------------------ */

static bool site_network_up(void)
{
    sys_status_t st;
    if (sys_status_get(&st) != ESP_OK) {
        return false;
    }
    return st.wifi_ip[0] != '\0' && strcmp(st.wifi_ip, "0.0.0.0") != 0;
}

static esp_err_t normalize_base_url(const char *in, char *out, size_t out_len)
{
    if (in == NULL || out == NULL || out_len < 16) {
        return ESP_ERR_INVALID_ARG;
    }
    while (*in != '\0' && isspace((unsigned char)*in)) {
        in++;
    }
    if (strncmp(in, "http://", 7) != 0 && strncmp(in, "https://", 8) != 0) {
        return ESP_ERR_INVALID_ARG;
    }
    size_t len = strlen(in);
    while (len > 0 && isspace((unsigned char)in[len - 1])) {
        len--;
    }
    while (len > 8 && in[len - 1] == '/') {
        len--;
    }
    if (len == 0 || len >= out_len) {
        return ESP_ERR_INVALID_SIZE;
    }
    for (size_t i = 0; i < len; i++) {
        const unsigned char c = (unsigned char)in[i];
        if (c <= 0x20 || c >= 0x7F || c == '"' || c == '\\') {
            return ESP_ERR_INVALID_ARG;
        }
    }
    memcpy(out, in, len);
    out[len] = '\0';
    return ESP_OK;
}

static void utf8_trim_incomplete_tail(char *s)
{
    if (s == NULL || s[0] == '\0') {
        return;
    }
    size_t len = strlen(s);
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

static uint32_t parse_yyyymmdd(const char *s)
{
    if (s == NULL || strlen(s) < 10) {
        return 0;
    }
    int y = 0, m = 0, d = 0;
    if (sscanf(s, "%d-%d-%d", &y, &m, &d) != 3) {
        return 0;
    }
    if (y < 1970 || y > 2100 || m < 1 || m > 12 || d < 1 || d > 31) {
        return 0;
    }
    return (uint32_t)y * 10000u + (uint32_t)m * 100u + (uint32_t)d;
}

static void format_yyyymmdd(uint32_t ymd, char *out, size_t out_len)
{
    if (out == NULL || out_len == 0) {
        return;
    }
    if (ymd == 0) {
        out[0] = '\0';
        return;
    }
    const unsigned y = (unsigned)(ymd / 10000u);
    const unsigned m = (unsigned)((ymd / 100u) % 100u);
    const unsigned d = (unsigned)(ymd % 100u);
    snprintf(out, out_len, "%04u-%02u-%02u", y, m, d);
}

static void json_copy_str(const cJSON *obj, const char *key, char *dst, size_t dst_len)
{
    if (dst == NULL || dst_len == 0) {
        return;
    }
    dst[0] = '\0';
    if (obj == NULL) {
        return;
    }
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (cJSON_IsString(item) && item->valuestring != NULL) {
        strlcpy(dst, item->valuestring, dst_len);
        utf8_trim_incomplete_tail(dst);
    }
}

static void normalize_category_short(const char *in, char *out, size_t out_len)
{
    if (out == NULL || out_len == 0) {
        return;
    }
    if (in == NULL || in[0] == '\0') {
        strlcpy(out, "文章", out_len);
        return;
    }
    if (strcmp(in, "tech") == 0 || strstr(in, "技术") != NULL) {
        strlcpy(out, "技术", out_len);
        return;
    }
    if (strcmp(in, "life") == 0 || strstr(in, "生活") != NULL) {
        strlcpy(out, "生活", out_len);
        return;
    }
    strlcpy(out, in, out_len);
}

/* ------------------------------------------------------------------------ */
/* HTTP GET (PSRAM buffer + sys_net_lock)                                    */
/* ------------------------------------------------------------------------ */

typedef struct {
    char *buf;
    size_t len;
    size_t cap;
    size_t max_len;
    bool overflow;
} site_http_body_t;

static esp_err_t site_http_event_cb(esp_http_client_event_t *evt)
{
    site_http_body_t *ctx = (site_http_body_t *)evt->user_data;
    if (ctx == NULL) {
        return ESP_OK;
    }
    if (evt->event_id == HTTP_EVENT_REDIRECT) {
        ctx->len = 0;
        ctx->overflow = false;
        if (ctx->buf != NULL) {
            ctx->buf[0] = '\0';
        }
        return ESP_OK;
    }
    if (evt->event_id != HTTP_EVENT_ON_DATA || evt->data_len <= 0) {
        return ESP_OK;
    }
    if (ctx->overflow) {
        return ESP_OK;
    }
    const size_t limit = ctx->max_len > 0 ? ctx->max_len : SITE_MAX_HTTP_BODY;
    const size_t add = (size_t)evt->data_len;
    if (ctx->len + add >= limit) {
        ctx->overflow = true;
        return ESP_OK;
    }

    if (ctx->buf == NULL) {
        ctx->cap = 4096;
        while (ctx->cap < add + 1) {
            ctx->cap *= 2;
        }
        if (ctx->cap > limit) {
            ctx->cap = limit;
        }
        ctx->buf = heap_caps_malloc_prefer(ctx->cap, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
        if (ctx->buf == NULL) {
            ctx->overflow = true;
            return ESP_OK;
        }
    } else if (ctx->len + add + 1 > ctx->cap) {
        size_t new_cap = ctx->cap * 2;
        while (new_cap < ctx->len + add + 1) {
            new_cap *= 2;
        }
        if (new_cap > limit) {
            new_cap = limit;
        }
        char *grown = heap_caps_realloc_prefer(ctx->buf, new_cap, 2,
                                               MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
        if (grown == NULL) {
            ctx->overflow = true;
            return ESP_OK;
        }
        ctx->buf = grown;
        ctx->cap = new_cap;
    }

    memcpy(ctx->buf + ctx->len, evt->data, add);
    ctx->len += add;
    ctx->buf[ctx->len] = '\0';
    return ESP_OK;
}

static esp_err_t site_http_get_ex(const char *url, size_t max_len, const char *accept,
                                  char **out_body, size_t *out_len, int *out_status)
{
    if (url == NULL || out_body == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *out_body = NULL;
    if (out_len != NULL) {
        *out_len = 0;
    }
    if (out_status != NULL) {
        *out_status = 0;
    }

    const esp_err_t lock_err = sys_net_lock(SYS_NET_LOCK_DEFAULT_MS);
    if (lock_err != ESP_OK) {
        SYS_LOGW(TAG, "network lock busy: %s", esp_err_to_name(lock_err));
        return lock_err;
    }

    site_http_body_t ctx = {
        .max_len = max_len > 0 ? max_len : SITE_MAX_HTTP_BODY,
    };
    const esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .timeout_ms = SITE_HTTP_TIMEOUT_MS,
        .event_handler = site_http_event_cb,
        .user_data = &ctx,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .keep_alive_enable = false,
        .disable_auto_redirect = false,
        .buffer_size = 2048,
        .buffer_size_tx = 1024,
    };

    esp_err_t err = ESP_OK;
    int status = 0;
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (client == NULL) {
        sys_net_unlock();
        return ESP_ERR_NO_MEM;
    }

    (void)esp_http_client_set_header(client, "Accept",
                                     accept != NULL ? accept : "application/json, application/xml, text/xml");
    err = esp_http_client_perform(client);
    status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);
    sys_net_unlock();

    if (out_status != NULL) {
        *out_status = status;
    }
    if (err != ESP_OK) {
        heap_caps_free(ctx.buf);
        return err;
    }
    if (ctx.overflow) {
        heap_caps_free(ctx.buf);
        return ESP_ERR_INVALID_SIZE;
    }
    if (status != 200 || ctx.buf == NULL || ctx.len == 0) {
        SYS_LOGW(TAG, "GET %s -> HTTP %d (len=%u)", url, status, (unsigned)ctx.len);
        heap_caps_free(ctx.buf);
        return (status == 404) ? ESP_ERR_NOT_FOUND : ESP_ERR_INVALID_RESPONSE;
    }

    *out_body = ctx.buf;
    if (out_len != NULL) {
        *out_len = ctx.len;
    }
    return ESP_OK;
}

static esp_err_t site_http_get(const char *url, char **out_body, int *out_status)
{
    return site_http_get_ex(url, SITE_MAX_HTTP_BODY, NULL, out_body, NULL, out_status);
}

/* ------------------------------------------------------------------------ */
/* GitHub Contributions Parser & Cache                                       */
/* ------------------------------------------------------------------------ */

static void compute_github_stats(site_github_data_t *gh)
{
    gh->active_days = 0;
    gh->streak_longest = 0;
    gh->streak_current = 0;
    gh->today_count = 0;

    if (gh->day_count == 0) {
        return;
    }

    uint16_t run = 0;
    uint32_t sum_counts = 0;
    for (uint16_t i = 0; i < gh->day_count; i++) {
        sum_counts += gh->counts[i];
        if (gh->counts[i] > 0) {
            gh->active_days++;
            run++;
            if (run > gh->streak_longest) {
                gh->streak_longest = run;
            }
        } else {
            run = 0;
        }
    }
    if (gh->total == 0 && sum_counts > 0) {
        gh->total = sum_counts;
    }

    gh->today_count = gh->counts[gh->day_count - 1];

    /* GitHub-style current streak: if today is 0 but yesterday > 0, count from yesterday. */
    int idx = (int)gh->day_count - 1;
    if (gh->counts[idx] == 0 && idx > 0 && gh->counts[idx - 1] > 0) {
        idx--;
    }
    uint16_t cur = 0;
    while (idx >= 0 && gh->counts[idx] > 0) {
        cur++;
        idx--;
    }
    gh->streak_current = cur;
}

static esp_err_t parse_github_json(const char *json_str, int64_t fallback_ts, site_github_data_t *out)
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
        return ESP_ERR_INVALID_RESPONSE;
    }

    const cJSON *arr = cJSON_GetObjectItemCaseSensitive(root, "contributions");
    if (!cJSON_IsArray(arr)) {
        cJSON_Delete(root);
        return ESP_ERR_INVALID_RESPONSE;
    }

    memset(out, 0, sizeof(*out));
    json_copy_str(root, "username", out->username, sizeof(out->username));
    if (out->username[0] == '\0') {
        strlcpy(out->username, "github", sizeof(out->username));
    }
    json_copy_str(root, "generatedAt", out->generated_at, sizeof(out->generated_at));
    json_copy_str(root, "from", out->from_date, sizeof(out->from_date));
    json_copy_str(root, "to", out->to_date, sizeof(out->to_date));

    const cJSON *j_total = cJSON_GetObjectItemCaseSensitive(root, "total");
    if (cJSON_IsNumber(j_total) && j_total->valuedouble >= 0) {
        out->total = (uint32_t)j_total->valuedouble;
    }

    const cJSON *j_ts = cJSON_GetObjectItemCaseSensitive(root, "update_ts");
    if (cJSON_IsNumber(j_ts) && j_ts->valuedouble > 0) {
        out->update_ts = (int64_t)j_ts->valuedouble;
    } else {
        out->update_ts = fallback_ts;
    }

    const int n = cJSON_GetArraySize(arr);
    const int start = (n > SITE_GH_MAX_DAYS) ? (n - SITE_GH_MAX_DAYS) : 0;
    uint16_t count_out = 0;

    for (int i = start; i < n && count_out < SITE_GH_MAX_DAYS; i++) {
        const cJSON *item = cJSON_GetArrayItem(arr, i);
        if (!cJSON_IsObject(item)) {
            continue;
        }
        const cJSON *j_date = cJSON_GetObjectItemCaseSensitive(item, "date");
        const cJSON *j_cnt = cJSON_GetObjectItemCaseSensitive(item, "count");
        const cJSON *j_lvl = cJSON_GetObjectItemCaseSensitive(item, "level");

        const uint32_t ymd = cJSON_IsString(j_date) ? parse_yyyymmdd(j_date->valuestring) : 0;
        if (ymd == 0) {
            continue;
        }

        int cnt = cJSON_IsNumber(j_cnt) ? j_cnt->valueint : 0;
        if (cnt < 0) cnt = 0;
        if (cnt > 65535) cnt = 65535;

        int lvl = cJSON_IsNumber(j_lvl) ? j_lvl->valueint : 0;
        if (lvl < 0) lvl = 0;
        if (lvl > 4) lvl = 4;

        out->yyyymmdd[count_out] = ymd;
        out->counts[count_out] = (uint16_t)cnt;
        out->levels[count_out] = (uint8_t)lvl;
        count_out++;
    }

    cJSON_Delete(root);

    if (count_out == 0) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    out->day_count = count_out;
    compute_github_stats(out);
    out->valid = true;
    return ESP_OK;
}

static esp_err_t save_github_cache(const site_github_data_t *gh)
{
    if (gh == NULL || !gh->valid || !storage_available()) {
        return ESP_ERR_INVALID_STATE;
    }

    cJSON *root = cJSON_CreateObject();
    if (root == NULL) {
        return ESP_ERR_NO_MEM;
    }
    cJSON_AddStringToObject(root, "username", gh->username);
    cJSON_AddStringToObject(root, "generatedAt", gh->generated_at);
    cJSON_AddStringToObject(root, "from", gh->from_date);
    cJSON_AddStringToObject(root, "to", gh->to_date);
    cJSON_AddNumberToObject(root, "total", (double)gh->total);
    cJSON_AddNumberToObject(root, "update_ts", (double)gh->update_ts);

    cJSON *arr = cJSON_AddArrayToObject(root, "contributions");
    if (arr == NULL) {
        cJSON_Delete(root);
        return ESP_ERR_NO_MEM;
    }
    char dbuf[16];
    for (uint16_t i = 0; i < gh->day_count; i++) {
        cJSON *it = cJSON_CreateObject();
        if (it == NULL) {
            cJSON_Delete(root);
            return ESP_ERR_NO_MEM;
        }
        format_yyyymmdd(gh->yyyymmdd[i], dbuf, sizeof(dbuf));
        cJSON_AddStringToObject(it, "date", dbuf);
        cJSON_AddNumberToObject(it, "count", gh->counts[i]);
        cJSON_AddNumberToObject(it, "level", gh->levels[i]);
        cJSON_AddItemToArray(arr, it);
    }

    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (json == NULL) {
        return ESP_ERR_NO_MEM;
    }
    const esp_err_t err = storage_write_cache(SITE_GH_CACHE_FILE, json, strlen(json));
    cJSON_free(json);
    return err;
}

/* ------------------------------------------------------------------------ */
/* Blog JSON + RSS Fallback Parser & Cache                                   */
/* ------------------------------------------------------------------------ */

static esp_err_t parse_blog_json(const char *json_str, int64_t fallback_ts, site_blog_data_t *out)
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
        return ESP_ERR_INVALID_RESPONSE;
    }

    const cJSON *arr = cJSON_GetObjectItemCaseSensitive(root, "posts");
    if (!cJSON_IsArray(arr)) {
        cJSON_Delete(root);
        return ESP_ERR_INVALID_RESPONSE;
    }

    memset(out, 0, sizeof(*out));
    const cJSON *j_site = cJSON_GetObjectItemCaseSensitive(root, "site");
    if (cJSON_IsObject(j_site)) {
        json_copy_str(j_site, "brand", out->site_title, sizeof(out->site_title));
    }
    if (out->site_title[0] == '\0') {
        strlcpy(out->site_title, "Personal Blog", sizeof(out->site_title));
    }

    const cJSON *j_rss = cJSON_GetObjectItemCaseSensitive(root, "from_rss_fallback");
    out->from_rss_fallback = cJSON_IsBool(j_rss) && cJSON_IsTrue(j_rss);

    const cJSON *j_ts = cJSON_GetObjectItemCaseSensitive(root, "update_ts");
    if (cJSON_IsNumber(j_ts) && j_ts->valuedouble > 0) {
        out->update_ts = (int64_t)j_ts->valuedouble;
    } else {
        out->update_ts = fallback_ts;
    }

    const int n = cJSON_GetArraySize(arr);
    const cJSON *j_total = cJSON_GetObjectItemCaseSensitive(root, "total");
    out->total_posts = (cJSON_IsNumber(j_total) && j_total->valueint >= 0)
                           ? (uint16_t)j_total->valueint
                           : (uint16_t)n;

    uint8_t cnt = 0;
    for (int i = 0; i < n && cnt < SITE_BLOG_MAX_POSTS; i++) {
        const cJSON *it = cJSON_GetArrayItem(arr, i);
        if (!cJSON_IsObject(it)) {
            continue;
        }
        site_blog_post_t *p = &out->posts[cnt];
        json_copy_str(it, "slug", p->slug, sizeof(p->slug));
        json_copy_str(it, "title", p->title, sizeof(p->title));
        json_copy_str(it, "description", p->description, sizeof(p->description));
        json_copy_str(it, "url", p->url, sizeof(p->url));

        const cJSON *j_pub = cJSON_GetObjectItemCaseSensitive(it, "pubDate");
        if (cJSON_IsString(j_pub) && j_pub->valuestring != NULL) {
            strlcpy(p->date, j_pub->valuestring, sizeof(p->date));
            if (strlen(p->date) > 10) {
                p->date[10] = '\0';
            }
        }

        const cJSON *j_cat_short = cJSON_GetObjectItemCaseSensitive(it, "categoryShort");
        const cJSON *j_cat_lbl = cJSON_GetObjectItemCaseSensitive(it, "categoryLabel");
        const cJSON *j_cat = cJSON_GetObjectItemCaseSensitive(it, "category");
        const char *cat_raw = cJSON_IsString(j_cat_short) ? j_cat_short->valuestring
                              : (cJSON_IsString(j_cat_lbl) ? j_cat_lbl->valuestring
                              : (cJSON_IsString(j_cat) ? j_cat->valuestring : ""));
        normalize_category_short(cat_raw, p->category, sizeof(p->category));

        const cJSON *j_pin = cJSON_GetObjectItemCaseSensitive(it, "pinned");
        p->pinned = cJSON_IsBool(j_pin) && cJSON_IsTrue(j_pin);

        if (p->title[0] != '\0') {
            cnt++;
        }
    }

    cJSON_Delete(root);
    out->post_count = cnt;
    out->valid = (cnt > 0 || out->total_posts == 0);
    return ESP_OK;
}

static void xml_strip_cdata_and_unescape(char *s)
{
    if (s == NULL || s[0] == '\0') {
        return;
    }

    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) {
        s[--len] = '\0';
    }
    char *p = s;
    while (*p != '\0' && isspace((unsigned char)*p)) {
        p++;
    }

    if (strncmp(p, "<![CDATA[", 9) == 0) {
        p += 9;
        char *end = strstr(p, "]]>");
        if (end != NULL) {
            *end = '\0';
        }
    }

    char *dst = s;
    while (*p != '\0') {
        if (*p == '&') {
            if (strncmp(p, "&amp;", 5) == 0) {
                *dst++ = '&';
                p += 5;
                continue;
            }
            if (strncmp(p, "&lt;", 4) == 0) {
                *dst++ = '<';
                p += 4;
                continue;
            }
            if (strncmp(p, "&gt;", 4) == 0) {
                *dst++ = '>';
                p += 4;
                continue;
            }
            if (strncmp(p, "&quot;", 6) == 0) {
                *dst++ = '"';
                p += 6;
                continue;
            }
            if (strncmp(p, "&apos;", 6) == 0) {
                *dst++ = '\'';
                p += 6;
                continue;
            }
            if (strncmp(p, "&#39;", 5) == 0) {
                *dst++ = '\'';
                p += 5;
                continue;
            }
            if (p[1] == '#') {
                char *semi = strchr(p, ';');
                if (semi != NULL && (semi - p) <= 8) {
                    unsigned long code = 0;
                    if (p[2] == 'x' || p[2] == 'X') {
                        code = strtoul(p + 3, NULL, 16);
                    } else {
                        code = strtoul(p + 2, NULL, 10);
                    }
                    if (code >= 0x20 && code <= 0x7E) {
                        *dst++ = (char)code;
                        p = semi + 1;
                        continue;
                    }
                }
            }
        }
        *dst++ = *p++;
    }
    *dst = '\0';
}

static bool rss_extract_tag(const char *start, const char *end, const char *tag,
                            char *out, size_t out_len)
{
    if (start == NULL || end == NULL || tag == NULL || out == NULL || out_len == 0) {
        return false;
    }
    out[0] = '\0';

    char open_pat[32];
    char close_pat[32];
    snprintf(open_pat, sizeof(open_pat), "<%s", tag);
    snprintf(close_pat, sizeof(close_pat), "</%s>", tag);

    const size_t open_len = strlen(open_pat);
    const char *cursor = start;
    const char *val_start = NULL;

    while (cursor < end) {
        const char *hit = strstr(cursor, open_pat);
        if (hit == NULL || hit >= end) {
            return false;
        }
        const char after = hit[open_len];
        if (after == '>' || isspace((unsigned char)after)) {
            const char *gt = strchr(hit + open_len, '>');
            if (gt == NULL || gt >= end) {
                return false;
            }
            if (gt > hit && gt[-1] == '/') {
                cursor = gt + 1;
                continue;
            }
            val_start = gt + 1;
            break;
        }
        cursor = hit + open_len;
    }

    if (val_start == NULL) {
        return false;
    }

    const char *val_end = strstr(val_start, close_pat);
    if (val_end == NULL || val_end > end) {
        return false;
    }

    size_t copy_len = (size_t)(val_end - val_start);
    if (copy_len >= out_len) {
        copy_len = out_len - 1;
    }
    memcpy(out, val_start, copy_len);
    out[copy_len] = '\0';
    utf8_trim_incomplete_tail(out);
    xml_strip_cdata_and_unescape(out);
    return true;
}

static void rss_parse_pubdate(const char *rfc2822, char *out, size_t out_len)
{
    if (out == NULL || out_len == 0) {
        return;
    }
    out[0] = '\0';
    if (rfc2822 == NULL || rfc2822[0] == '\0') {
        return;
    }

    /* Check if already ISO YYYY-MM-DD */
    if (isdigit((unsigned char)rfc2822[0]) && strlen(rfc2822) >= 10 &&
        rfc2822[4] == '-' && rfc2822[7] == '-') {
        strlcpy(out, rfc2822, out_len);
        if (strlen(out) > 10) {
            out[10] = '\0';
        }
        return;
    }

    const char *p = strchr(rfc2822, ',');
    p = (p != NULL) ? (p + 1) : rfc2822;
    while (*p != '\0' && isspace((unsigned char)*p)) {
        p++;
    }

    int day = 0;
    char mon_str[8] = { 0 };
    int year = 0;
    if (sscanf(p, "%d %7s %d", &day, mon_str, &year) != 3) {
        return;
    }

    static const char *const months[12] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    int mon = 0;
    for (int i = 0; i < 12; i++) {
        if (strncasecmp(mon_str, months[i], 3) == 0) {
            mon = i + 1;
            break;
        }
    }
    if (mon == 0 || year < 1970 || year > 2100 || day < 1 || day > 31) {
        return;
    }
    snprintf(out, out_len, "%04d-%02d-%02d", year, mon, day);
}

static void extract_slug_from_url(const char *url, char *out, size_t out_len)
{
    if (out == NULL || out_len == 0) {
        return;
    }
    out[0] = '\0';
    if (url == NULL || url[0] == '\0') {
        return;
    }
    size_t len = strlen(url);
    while (len > 0 && url[len - 1] == '/') {
        len--;
    }
    size_t start = len;
    while (start > 0 && url[start - 1] != '/') {
        start--;
    }
    size_t seg_len = len - start;
    if (seg_len >= out_len) {
        seg_len = out_len - 1;
    }
    memcpy(out, url + start, seg_len);
    out[seg_len] = '\0';
}

static esp_err_t parse_blog_rss(const char *xml, int64_t now_ts, site_blog_data_t *out)
{
    if (xml == NULL || out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    const char *first_item = strstr(xml, "<item");
    if (first_item == NULL) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    memset(out, 0, sizeof(*out));
    out->from_rss_fallback = true;
    out->update_ts = now_ts;

    if (!rss_extract_tag(xml, first_item, "title", out->site_title, sizeof(out->site_title)) ||
        out->site_title[0] == '\0') {
        strlcpy(out->site_title, "Personal Blog", sizeof(out->site_title));
    }

    const char *cursor = first_item;
    uint8_t cnt = 0;

    while (cursor != NULL && cnt < SITE_BLOG_MAX_POSTS) {
        const char *item_start = strstr(cursor, "<item");
        if (item_start == NULL) {
            break;
        }
        const char *item_end = strstr(item_start, "</item>");
        if (item_end == NULL) {
            break;
        }

        site_blog_post_t *p = &out->posts[cnt];
        (void)rss_extract_tag(item_start, item_end, "title", p->title, sizeof(p->title));
        (void)rss_extract_tag(item_start, item_end, "description", p->description, sizeof(p->description));
        (void)rss_extract_tag(item_start, item_end, "link", p->url, sizeof(p->url));

        char raw_date[48] = { 0 };
        if (rss_extract_tag(item_start, item_end, "pubDate", raw_date, sizeof(raw_date))) {
            rss_parse_pubdate(raw_date, p->date, sizeof(p->date));
        }

        char raw_cat[48] = { 0 };
        (void)rss_extract_tag(item_start, item_end, "category", raw_cat, sizeof(raw_cat));
        normalize_category_short(raw_cat, p->category, sizeof(p->category));
        extract_slug_from_url(p->url, p->slug, sizeof(p->slug));

        if (p->title[0] != '\0') {
            cnt++;
        }
        cursor = item_end + 7;
    }

    if (cnt == 0) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    out->post_count = cnt;
    out->total_posts = cnt;
    out->valid = true;
    return ESP_OK;
}

static esp_err_t save_blog_cache(const site_blog_data_t *blog)
{
    if (blog == NULL || !blog->valid || !storage_available()) {
        return ESP_ERR_INVALID_STATE;
    }

    cJSON *root = cJSON_CreateObject();
    if (root == NULL) {
        return ESP_ERR_NO_MEM;
    }

    cJSON *site_obj = cJSON_AddObjectToObject(root, "site");
    if (site_obj != NULL) {
        cJSON_AddStringToObject(site_obj, "brand", blog->site_title);
    }
    cJSON_AddNumberToObject(root, "total", blog->total_posts);
    cJSON_AddBoolToObject(root, "from_rss_fallback", blog->from_rss_fallback);
    cJSON_AddNumberToObject(root, "update_ts", (double)blog->update_ts);

    cJSON *arr = cJSON_AddArrayToObject(root, "posts");
    if (arr == NULL) {
        cJSON_Delete(root);
        return ESP_ERR_NO_MEM;
    }

    for (uint8_t i = 0; i < blog->post_count && i < SITE_BLOG_MAX_POSTS; i++) {
        const site_blog_post_t *p = &blog->posts[i];
        cJSON *it = cJSON_CreateObject();
        if (it == NULL) {
            cJSON_Delete(root);
            return ESP_ERR_NO_MEM;
        }
        cJSON_AddStringToObject(it, "slug", p->slug);
        cJSON_AddStringToObject(it, "title", p->title);
        cJSON_AddStringToObject(it, "description", p->description);
        cJSON_AddStringToObject(it, "categoryShort", p->category);
        cJSON_AddStringToObject(it, "pubDate", p->date);
        cJSON_AddStringToObject(it, "url", p->url);
        cJSON_AddBoolToObject(it, "pinned", p->pinned);
        cJSON_AddItemToArray(arr, it);
    }

    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (json == NULL) {
        return ESP_ERR_NO_MEM;
    }
    const esp_err_t err = storage_write_cache(SITE_BLOG_CACHE_FILE, json, strlen(json));
    cJSON_free(json);
    return err;
}

/* ------------------------------------------------------------------------ */
/* Avatar Decode (JPEG / PNG), Bilinear Scale -> SITE_AVATAR_SIZE RGB565 & Cache */
/* ------------------------------------------------------------------------ */

typedef struct {
    const uint8_t *data;
    size_t len;
    size_t pos;
} png_mem_reader_t;

static void png_mem_read_cb(png_structp png_ptr, png_bytep dst, png_size_t count)
{
    png_mem_reader_t *r = (png_mem_reader_t *)png_get_io_ptr(png_ptr);
    if (r == NULL || r->pos + count > r->len) {
        png_error(png_ptr, "unexpected eof");
        return;
    }
    memcpy(dst, r->data + r->pos, count);
    r->pos += count;
}

static esp_err_t decode_jpeg_to_rgb888(const uint8_t *src, size_t src_len,
                                       uint8_t **out_rgb888, uint16_t *out_w, uint16_t *out_h)
{
    jpeg_dec_config_t config = DEFAULT_JPEG_DEC_CONFIG();
    config.output_type = JPEG_PIXEL_FORMAT_RGB888;

    jpeg_dec_handle_t dec = NULL;
    if (jpeg_dec_open(&config, &dec) != JPEG_ERR_OK || dec == NULL) {
        return ESP_FAIL;
    }

    const size_t in_alloc = (src_len + 15u) & ~15u;
    uint8_t *aligned_in = heap_caps_aligned_alloc(16, in_alloc, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (aligned_in == NULL) {
        jpeg_dec_close(dec);
        return ESP_ERR_NO_MEM;
    }
    memcpy(aligned_in, src, src_len);
    if (in_alloc > src_len) {
        memset(aligned_in + src_len, 0, in_alloc - src_len);
    }

    jpeg_dec_io_t io = {
        .inbuf = aligned_in,
        .inbuf_len = (int)src_len,
    };
    jpeg_dec_header_info_t info = { 0 };
    if (jpeg_dec_parse_header(dec, &io, &info) != JPEG_ERR_OK) {
        heap_caps_free(aligned_in);
        jpeg_dec_close(dec);
        return ESP_ERR_INVALID_RESPONSE;
    }
    if (info.width == 0 || info.height == 0 ||
        info.width > SITE_AVATAR_MAX_SRC_DIM || info.height > SITE_AVATAR_MAX_SRC_DIM) {
        heap_caps_free(aligned_in);
        jpeg_dec_close(dec);
        return ESP_ERR_INVALID_SIZE;
    }

    int out_len = 0;
    if (jpeg_dec_get_outbuf_len(dec, &out_len) != JPEG_ERR_OK ||
        out_len < (int)info.width * (int)info.height * 3) {
        out_len = (int)info.width * (int)info.height * 3;
    }

    const size_t out_alloc = ((size_t)out_len + 15u) & ~15u;
    uint8_t *out = heap_caps_aligned_alloc(16, out_alloc, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (out == NULL) {
        heap_caps_free(aligned_in);
        jpeg_dec_close(dec);
        return ESP_ERR_NO_MEM;
    }

    io.outbuf = out;
    const jpeg_error_t jerr = jpeg_dec_process(dec, &io);
    heap_caps_free(aligned_in);
    jpeg_dec_close(dec);

    if (jerr != JPEG_ERR_OK) {
        heap_caps_free(out);
        return ESP_ERR_INVALID_RESPONSE;
    }

    *out_rgb888 = out;
    *out_w = info.width;
    *out_h = info.height;
    return ESP_OK;
}

static esp_err_t decode_png_to_rgb888(const uint8_t *src, size_t src_len,
                                      uint8_t **out_rgb888, uint16_t *out_w, uint16_t *out_h)
{
    png_structp png_ptr = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (png_ptr == NULL) {
        return ESP_ERR_NO_MEM;
    }
    png_infop info_ptr = png_create_info_struct(png_ptr);
    if (info_ptr == NULL) {
        png_destroy_read_struct(&png_ptr, NULL, NULL);
        return ESP_ERR_NO_MEM;
    }

    uint8_t * volatile rgb = NULL;
    png_bytep * volatile row_ptrs = NULL;

    if (setjmp(png_jmpbuf(png_ptr))) {
        heap_caps_free(row_ptrs);
        heap_caps_free(rgb);
        png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
        return ESP_ERR_INVALID_RESPONSE;
    }

    png_mem_reader_t reader = {
        .data = src,
        .len = src_len,
        .pos = 0,
    };
    png_set_read_fn(png_ptr, &reader, png_mem_read_cb);
    png_read_info(png_ptr, info_ptr);

    const png_uint_32 w = png_get_image_width(png_ptr, info_ptr);
    const png_uint_32 h = png_get_image_height(png_ptr, info_ptr);
    if (w == 0 || h == 0 || w > SITE_AVATAR_MAX_SRC_DIM || h > SITE_AVATAR_MAX_SRC_DIM) {
        png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
        return ESP_ERR_INVALID_SIZE;
    }

    const png_byte color_type = png_get_color_type(png_ptr, info_ptr);
    const png_byte bit_depth = png_get_bit_depth(png_ptr, info_ptr);

    if (bit_depth == 16) {
        png_set_strip_16(png_ptr);
    }
    if (color_type == PNG_COLOR_TYPE_PALETTE) {
        png_set_palette_to_rgb(png_ptr);
    }
    if (color_type == PNG_COLOR_TYPE_GRAY && bit_depth < 8) {
        png_set_expand_gray_1_2_4_to_8(png_ptr);
    }
    if (png_get_valid(png_ptr, info_ptr, PNG_INFO_tRNS)) {
        png_set_tRNS_to_alpha(png_ptr);
    }
    if (color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_GRAY_ALPHA) {
        png_set_gray_to_rgb(png_ptr);
    }

    /* Composite transparent pixels onto dark card background (#121215). */
    png_color_16 bg = {
        .index = 0,
        .red = 0x12,
        .green = 0x12,
        .blue = 0x15,
        .gray = 0x12,
    };
    png_set_background(png_ptr, &bg, PNG_BACKGROUND_GAMMA_SCREEN, 0, 1.0);
    png_read_update_info(png_ptr, info_ptr);

    const png_size_t rowbytes = png_get_rowbytes(png_ptr, info_ptr);
    if (rowbytes != (png_size_t)w * 3) {
        png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
        return ESP_ERR_INVALID_RESPONSE;
    }

    rgb = heap_caps_malloc_prefer((size_t)w * (size_t)h * 3, 2,
                                  MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    row_ptrs = heap_caps_malloc_prefer((size_t)h * sizeof(png_bytep), 2,
                                       MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (rgb == NULL || row_ptrs == NULL) {
        heap_caps_free(row_ptrs);
        heap_caps_free(rgb);
        png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
        return ESP_ERR_NO_MEM;
    }

    for (png_uint_32 y = 0; y < h; y++) {
        row_ptrs[y] = rgb + (size_t)y * rowbytes;
    }

    png_read_image(png_ptr, row_ptrs);
    png_read_end(png_ptr, NULL);

    heap_caps_free(row_ptrs);
    png_destroy_read_struct(&png_ptr, &info_ptr, NULL);

    *out_rgb888 = rgb;
    *out_w = (uint16_t)w;
    *out_h = (uint16_t)h;
    return ESP_OK;
}

static void scale_rgb888_to_rgb565(const uint8_t *src, uint16_t sw, uint16_t sh,
                                   uint8_t *dst565, uint16_t dw, uint16_t dh)
{
    for (uint16_t dy = 0; dy < dh; dy++) {
        const int32_t sy_fp = (((int32_t)dy * 2 + 1) * (int32_t)sh * 128) / (int32_t)dh - 128;
        int32_t y0 = sy_fp >> 8;
        int32_t fy = sy_fp & 0xFF;
        if (y0 < 0) {
            y0 = 0;
            fy = 0;
        }
        int32_t y1 = y0 + 1;
        if (y1 >= (int32_t)sh) {
            y1 = (int32_t)sh - 1;
        }

        for (uint16_t dx = 0; dx < dw; dx++) {
            const int32_t sx_fp = (((int32_t)dx * 2 + 1) * (int32_t)sw * 128) / (int32_t)dw - 128;
            int32_t x0 = sx_fp >> 8;
            int32_t fx = sx_fp & 0xFF;
            if (x0 < 0) {
                x0 = 0;
                fx = 0;
            }
            int32_t x1 = x0 + 1;
            if (x1 >= (int32_t)sw) {
                x1 = (int32_t)sw - 1;
            }

            const uint8_t *p00 = src + ((size_t)y0 * sw + (size_t)x0) * 3;
            const uint8_t *p10 = src + ((size_t)y0 * sw + (size_t)x1) * 3;
            const uint8_t *p01 = src + ((size_t)y1 * sw + (size_t)x0) * 3;
            const uint8_t *p11 = src + ((size_t)y1 * sw + (size_t)x1) * 3;

            const int32_t w00 = (256 - fx) * (256 - fy);
            const int32_t w10 = fx * (256 - fy);
            const int32_t w01 = (256 - fx) * fy;
            const int32_t w11 = fx * fy;

            const uint32_t r = (uint32_t)((p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11 + 32768) >> 16);
            const uint32_t g = (uint32_t)((p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11 + 32768) >> 16);
            const uint32_t b = (uint32_t)((p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11 + 32768) >> 16);

            const uint16_t px = (uint16_t)(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | ((b & 0xFFu) >> 3));
            const size_t di = ((size_t)dy * dw + dx) * 2;
            dst565[di + 0] = (uint8_t)(px & 0xFFu);
            dst565[di + 1] = (uint8_t)((px >> 8) & 0xFFu);
        }
    }
}

static esp_err_t decode_avatar_to_rgb565(const uint8_t *data, size_t len, uint8_t *out565)
{
    if (data == NULL || out565 == NULL || len < 8) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t *rgb888 = NULL;
    uint16_t sw = 0;
    uint16_t sh = 0;
    esp_err_t err = ESP_ERR_NOT_SUPPORTED;

    if (data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF) {
        err = decode_jpeg_to_rgb888(data, len, &rgb888, &sw, &sh);
    } else if (data[0] == 0x89 && data[1] == 0x50 && data[2] == 0x4E && data[3] == 0x47) {
        err = decode_png_to_rgb888(data, len, &rgb888, &sw, &sh);
    }
    if (err != ESP_OK || rgb888 == NULL) {
        return err;
    }

    scale_rgb888_to_rgb565(rgb888, sw, sh, out565, SITE_AVATAR_SIZE, SITE_AVATAR_SIZE);
    heap_caps_free(rgb888);
    SYS_LOGI(TAG, "avatar decoded %ux%u -> %dx%d RGB565",
             (unsigned)sw, (unsigned)sh, SITE_AVATAR_SIZE, SITE_AVATAR_SIZE);
    return ESP_OK;
}

static esp_err_t save_avatar_cache(const uint8_t *rgb565)
{
    if (rgb565 == NULL || !storage_available()) {
        return ESP_ERR_INVALID_STATE;
    }
    const size_t total = 8 + SITE_AVATAR_BYTES;
    uint8_t *buf = heap_caps_malloc_prefer(total, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (buf == NULL) {
        return ESP_ERR_NO_MEM;
    }
    memcpy(buf, SITE_AVATAR_HDR_MAGIC, 4);
    const uint16_t w = SITE_AVATAR_SIZE;
    const uint16_t h = SITE_AVATAR_SIZE;
    memcpy(buf + 4, &w, 2);
    memcpy(buf + 6, &h, 2);
    memcpy(buf + 8, rgb565, SITE_AVATAR_BYTES);

    const esp_err_t err = storage_write_cache(SITE_AVATAR_CACHE_NAME, buf, total);
    heap_caps_free(buf);
    return err;
}

static bool load_avatar_cache(void)
{
    if (!storage_available()) {
        return false;
    }
    const size_t total = 8 + SITE_AVATAR_BYTES;
    size_t len = total;
    uint8_t *buf = heap_caps_malloc_prefer(total, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (buf == NULL) {
        return false;
    }
    const esp_err_t err = storage_read_file(SITE_AVATAR_CACHE_FILE, buf, &len);
    if (err != ESP_OK || len != total) {
        heap_caps_free(buf);
        return false;
    }
    uint16_t w = 0, h = 0;
    memcpy(&w, buf + 4, 2);
    memcpy(&h, buf + 6, 2);
    if (memcmp(buf, SITE_AVATAR_HDR_MAGIC, 4) != 0 ||
        w != SITE_AVATAR_SIZE || h != SITE_AVATAR_SIZE) {
        heap_caps_free(buf);
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(s_avatar_rgb565, buf + 8, SITE_AVATAR_BYTES);
    s_avatar_valid = true;
    xSemaphoreGive(s_lock);
    heap_caps_free(buf);
    SYS_LOGI(TAG, "loaded avatar cache (%dx%d RGB565)", SITE_AVATAR_SIZE, SITE_AVATAR_SIZE);
    return true;
}

static bool fetch_and_update_avatar(const char *base_url, const char *username)
{
    char url[256];
    const char *accept = "image/jpeg, image/png, image/*";
    char *img_buf = NULL;
    size_t img_len = 0;
    int status = 0;
    bool got = false;

    const char *candidates[2] = { "/data/avatar.jpg", "/data/avatar.png" };
    for (size_t i = 0; i < 2; i++) {
        snprintf(url, sizeof(url), "%s%s", base_url, candidates[i]);
        if (site_http_get_ex(url, SITE_AVATAR_MAX_BYTES, accept, &img_buf, &img_len, &status) == ESP_OK &&
            img_buf != NULL) {
            got = true;
            break;
        }
    }

    if (!got && username != NULL && username[0] != '\0') {
        snprintf(url, sizeof(url), "https://avatars.githubusercontent.com/%s?s=96", username);
        if (site_http_get_ex(url, SITE_AVATAR_MAX_BYTES, accept, &img_buf, &img_len, &status) == ESP_OK &&
            img_buf != NULL) {
            got = true;
        }
    }

    if (!got || img_buf == NULL) {
        return false;
    }

    uint8_t *tmp565 = heap_caps_malloc_prefer(SITE_AVATAR_BYTES, 2,
                                              MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (tmp565 == NULL) {
        heap_caps_free(img_buf);
        return false;
    }

    const esp_err_t derr = decode_avatar_to_rgb565((const uint8_t *)img_buf, img_len, tmp565);
    heap_caps_free(img_buf);
    if (derr != ESP_OK) {
        SYS_LOGW(TAG, "avatar decode failed (%s)", esp_err_to_name(derr));
        heap_caps_free(tmp565);
        return false;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(s_avatar_rgb565, tmp565, SITE_AVATAR_BYTES);
    s_avatar_valid = true;
    s_avatar_ts = sys_time_ts();
    xSemaphoreGive(s_lock);

    (void)save_avatar_cache(tmp565);
    heap_caps_free(tmp565);
    return true;
}

static void load_caches_at_boot(void)
{
    if (!storage_available()) {
        return;
    }

    char *buf = NULL;
    size_t len = 0;
    bool loaded_any = false;

    if (storage_read_cache(SITE_GH_CACHE_FILE, &buf, &len) == ESP_OK && buf != NULL) {
        site_github_data_t *tmp = heap_caps_calloc_prefer(1, sizeof(site_github_data_t), 2,
                                                          MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
        if (tmp != NULL) {
            if (parse_github_json(buf, 0, tmp) == ESP_OK) {
                xSemaphoreTake(s_lock, portMAX_DELAY);
                s_gh = *tmp;
                xSemaphoreGive(s_lock);
                loaded_any = true;
                SYS_LOGI(TAG, "loaded GitHub cache (%u days, total=%lu)",
                         (unsigned)tmp->day_count, (unsigned long)tmp->total);
            }
            heap_caps_free(tmp);
        }
        free(buf);
        buf = NULL;
    }

    if (storage_read_cache(SITE_BLOG_CACHE_FILE, &buf, &len) == ESP_OK && buf != NULL) {
        site_blog_data_t *tmp = heap_caps_calloc_prefer(1, sizeof(site_blog_data_t), 2,
                                                        MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
        if (tmp != NULL) {
            if (parse_blog_json(buf, 0, tmp) == ESP_OK) {
                xSemaphoreTake(s_lock, portMAX_DELAY);
                s_blog = *tmp;
                xSemaphoreGive(s_lock);
                loaded_any = true;
                SYS_LOGI(TAG, "loaded blog cache (%u posts)", (unsigned)tmp->post_count);
            }
            heap_caps_free(tmp);
        }
        free(buf);
    }

    if (load_avatar_cache()) {
        loaded_any = true;
    }

    if (loaded_any) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_version++;
        xSemaphoreGive(s_lock);
    }
}

/* ------------------------------------------------------------------------ */
/* On-demand refresh worker                                                  */
/* ------------------------------------------------------------------------ */

static void site_refresh_worker(void *arg)
{
    (void)arg;

    char base_url[128];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(base_url, s_base_url, sizeof(base_url));
    xSemaphoreGive(s_lock);

    if (base_url[0] == '\0') {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_refreshing = false;
        s_worker_task = NULL;
        xSemaphoreGive(s_lock);
        vTaskDelete(NULL);
        return;
    }

    /* Wait for SNTP wall clock if using HTTPS so TLS cert validation does not fail (-0x3000). */
    if (strncmp(base_url, "https://", 8) == 0 && !sys_time_synced()) {
        SYS_LOGI(TAG, "waiting for SNTP clock before HTTPS site sync");
        for (int s = 0; s < SITE_SNTP_WAIT_MAX_S && !sys_time_synced(); s++) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            if (!site_network_up()) {
                break;
            }
        }
    }

    esp_err_t last_err = ESP_OK;
    bool gh_ok = false;
    bool blog_ok = false;
    bool avatar_ok = false;

    if (!site_network_up()) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_awaiting_ip = true;
        s_refreshing = false;
        s_worker_task = NULL;
        xSemaphoreGive(s_lock);
        last_err = ESP_ERR_INVALID_STATE;
        (void)sys_event_post_to(SITE_EVENT, SITE_EVENT_REFRESH_FAILED,
                                &last_err, sizeof(last_err));
        vTaskDelete(NULL);
        return;
    }

    char url[256];

    /* ---- Track 1: GitHub contributions JSON ---- */
    snprintf(url, sizeof(url), "%s/data/github-contributions.json", base_url);
    char *gh_body = NULL;
    int status = 0;
    esp_err_t err = site_http_get(url, &gh_body, &status);
    if (err == ESP_OK && gh_body != NULL) {
        site_github_data_t *gh_tmp = heap_caps_calloc_prefer(1, sizeof(site_github_data_t), 2,
                                                             MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
        if (gh_tmp != NULL) {
            err = parse_github_json(gh_body, sys_time_ts(), gh_tmp);
            if (err == ESP_OK) {
                xSemaphoreTake(s_lock, portMAX_DELAY);
                s_gh = *gh_tmp;
                xSemaphoreGive(s_lock);
                (void)save_github_cache(gh_tmp);
                gh_ok = true;
                SYS_LOGI(TAG, "GitHub synced: total=%lu, streak=%u, today=%u",
                         (unsigned long)gh_tmp->total,
                         (unsigned)gh_tmp->streak_current,
                         (unsigned)gh_tmp->today_count);
            } else {
                SYS_LOGW(TAG, "GitHub JSON parse failed");
                last_err = err;
            }
            heap_caps_free(gh_tmp);
        } else {
            last_err = ESP_ERR_NO_MEM;
        }
        heap_caps_free(gh_body);
    } else {
        last_err = err;
        SYS_LOGW(TAG, "GitHub fetch failed: %s (HTTP %d)", esp_err_to_name(err), status);
    }

    /* ---- Track 2: Blog feed JSON -> RSS XML fallback ---- */
    snprintf(url, sizeof(url), "%s/data/blog-feed.json", base_url);
    char *blog_body = NULL;
    status = 0;
    err = site_http_get(url, &blog_body, &status);

    site_blog_data_t *blog_tmp = heap_caps_calloc_prefer(1, sizeof(site_blog_data_t), 2,
                                                         MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (blog_tmp != NULL) {
        bool parsed = false;
        if (err == ESP_OK && blog_body != NULL) {
            if (parse_blog_json(blog_body, sys_time_ts(), blog_tmp) == ESP_OK) {
                parsed = true;
                SYS_LOGI(TAG, "blog JSON synced: %u posts", (unsigned)blog_tmp->post_count);
            }
        }
        if (blog_body != NULL) {
            heap_caps_free(blog_body);
            blog_body = NULL;
        }

        if (!parsed) {
            SYS_LOGI(TAG, "blog JSON unavailable (HTTP %d), falling back to /rss.xml", status);
            snprintf(url, sizeof(url), "%s/rss.xml", base_url);
            char *rss_body = NULL;
            err = site_http_get(url, &rss_body, &status);
            if (err == ESP_OK && rss_body != NULL) {
                if (parse_blog_rss(rss_body, sys_time_ts(), blog_tmp) == ESP_OK) {
                    parsed = true;
                    SYS_LOGI(TAG, "blog RSS fallback synced: %u posts", (unsigned)blog_tmp->post_count);
                } else {
                    last_err = ESP_ERR_INVALID_RESPONSE;
                    SYS_LOGW(TAG, "blog RSS parse failed");
                }
                heap_caps_free(rss_body);
            } else {
                last_err = err;
                SYS_LOGW(TAG, "blog RSS fetch failed: %s (HTTP %d)", esp_err_to_name(err), status);
            }
        }

        if (parsed) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            s_blog = *blog_tmp;
            xSemaphoreGive(s_lock);
            (void)save_blog_cache(blog_tmp);
            blog_ok = true;
        }
        heap_caps_free(blog_tmp);
    } else {
        if (blog_body != NULL) {
            heap_caps_free(blog_body);
        }
        last_err = ESP_ERR_NO_MEM;
    }

    /* ---- Track 3: Avatar (when missing or > 24h old) ---- */
    char gh_user[32] = { 0 };
    bool need_avatar = false;
    const int64_t now_ts = sys_time_ts();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(gh_user, s_gh.username, sizeof(gh_user));
    need_avatar = (gh_user[0] != '\0') &&
                  (!s_avatar_valid || s_avatar_ts <= 0 ||
                   (now_ts > 0 && (now_ts - s_avatar_ts) >= SITE_AVATAR_REFRESH_S));
    xSemaphoreGive(s_lock);

    if (need_avatar) {
        avatar_ok = fetch_and_update_avatar(base_url, gh_user);
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_refreshing = false;
    s_worker_task = NULL;
    s_refreshed_once = s_refreshed_once || gh_ok || blog_ok || avatar_ok;
    if (gh_ok || blog_ok || avatar_ok) {
        s_version++;
    }
    xSemaphoreGive(s_lock);

    if (gh_ok || blog_ok || avatar_ok) {
        (void)sys_event_post_to(SITE_EVENT, SITE_EVENT_UPDATED, NULL, 0);
        (void)sys_notify("site_changed", NULL);
    } else {
        if (last_err == ESP_OK) {
            last_err = ESP_FAIL;
        }
        (void)sys_event_post_to(SITE_EVENT, SITE_EVENT_REFRESH_FAILED,
                                &last_err, sizeof(last_err));
    }

    vTaskDelete(NULL);
}

/* ------------------------------------------------------------------------ */
/* Events & Timer                                                            */
/* ------------------------------------------------------------------------ */

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t event_id, void *data)
{
    (void)arg;
    (void)base;
    (void)event_id;
    (void)data;

    const bool now = site_network_up();
    const bool had = s_had_ip;
    s_had_ip = now;

    if (!now || had) {
        return;
    }

    bool should_refresh = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_awaiting_ip || !s_refreshed_once) {
        s_awaiting_ip = false;
        should_refresh = true;
    }
    xSemaphoreGive(s_lock);

    if (should_refresh) {
        SYS_LOGI(TAG, "network up - scheduling site sync");
        (void)site_refresh_async();
    }
}

static void refresh_timer_cb(void *arg)
{
    (void)arg;
    (void)site_refresh_async();
}

/* ------------------------------------------------------------------------ */
/* HTTP API (L1 http_router)                                                 */
/* ------------------------------------------------------------------------ */

static esp_err_t site_summary_get_handler(httpd_req_t *req)
{
    site_github_data_t *gh = heap_caps_calloc_prefer(1, sizeof(site_github_data_t), 2,
                                                     MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    site_blog_data_t *blog = heap_caps_calloc_prefer(1, sizeof(site_blog_data_t), 2,
                                                     MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (gh == NULL || blog == NULL) {
        heap_caps_free(gh);
        heap_caps_free(blog);
        return http_reply_esp_error(req, ESP_ERR_NO_MEM, "site summary");
    }

    char base_url[128];
    bool refreshing = false;
    uint32_t ver = 0;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    *gh = s_gh;
    *blog = s_blog;
    strlcpy(base_url, s_base_url, sizeof(base_url));
    refreshing = s_refreshing;
    ver = s_version;
    xSemaphoreGive(s_lock);

    cJSON *root = cJSON_CreateObject();
    if (root == NULL) {
        heap_caps_free(gh);
        heap_caps_free(blog);
        return http_reply_esp_error(req, ESP_ERR_NO_MEM, "site summary");
    }

    cJSON_AddStringToObject(root, "site_url", base_url);
    cJSON_AddBoolToObject(root, "refreshing", refreshing);
    cJSON_AddNumberToObject(root, "version", (double)ver);
    const int64_t latest_ts = (gh->update_ts > blog->update_ts) ? gh->update_ts : blog->update_ts;
    cJSON_AddNumberToObject(root, "update_ts", (double)latest_ts);

    cJSON *j_gh = cJSON_AddObjectToObject(root, "github");
    if (j_gh != NULL) {
        cJSON_AddBoolToObject(j_gh, "valid", gh->valid);
        cJSON_AddStringToObject(j_gh, "username", gh->username);
        cJSON_AddStringToObject(j_gh, "generated_at", gh->generated_at);
        cJSON_AddStringToObject(j_gh, "from", gh->from_date);
        cJSON_AddStringToObject(j_gh, "to", gh->to_date);
        cJSON_AddNumberToObject(j_gh, "total", (double)gh->total);
        cJSON_AddNumberToObject(j_gh, "today_count", gh->today_count);
        cJSON_AddNumberToObject(j_gh, "streak_current", gh->streak_current);
        cJSON_AddNumberToObject(j_gh, "streak_longest", gh->streak_longest);
        cJSON_AddNumberToObject(j_gh, "active_days", gh->active_days);
        cJSON_AddNumberToObject(j_gh, "day_count", gh->day_count);
        cJSON_AddNumberToObject(j_gh, "update_ts", (double)gh->update_ts);

        cJSON *lvls = cJSON_AddArrayToObject(j_gh, "levels");
        if (lvls != NULL && gh->valid) {
            for (uint16_t i = 0; i < gh->day_count && i < SITE_GH_MAX_DAYS; i++) {
                cJSON_AddItemToArray(lvls, cJSON_CreateNumber(gh->levels[i]));
            }
        }
    }

    cJSON *j_blog = cJSON_AddObjectToObject(root, "blog");
    if (j_blog != NULL) {
        cJSON_AddBoolToObject(j_blog, "valid", blog->valid);
        cJSON_AddStringToObject(j_blog, "site_title", blog->site_title);
        cJSON_AddNumberToObject(j_blog, "total_posts", blog->total_posts);
        cJSON_AddBoolToObject(j_blog, "from_rss_fallback", blog->from_rss_fallback);
        cJSON_AddNumberToObject(j_blog, "update_ts", (double)blog->update_ts);

        cJSON *posts = cJSON_AddArrayToObject(j_blog, "posts");
        if (posts != NULL && blog->valid) {
            for (uint8_t i = 0; i < blog->post_count && i < SITE_BLOG_MAX_POSTS; i++) {
                const site_blog_post_t *p = &blog->posts[i];
                cJSON *item = cJSON_CreateObject();
                if (item == NULL) {
                    continue;
                }
                cJSON_AddStringToObject(item, "slug", p->slug);
                cJSON_AddStringToObject(item, "title", p->title);
                cJSON_AddStringToObject(item, "description", p->description);
                cJSON_AddStringToObject(item, "category", p->category);
                cJSON_AddStringToObject(item, "date", p->date);
                cJSON_AddStringToObject(item, "url", p->url);
                cJSON_AddBoolToObject(item, "pinned", p->pinned);
                cJSON_AddItemToArray(posts, item);
            }
        }
    }

    heap_caps_free(gh);
    heap_caps_free(blog);

    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (json == NULL) {
        return http_reply_esp_error(req, ESP_ERR_NO_MEM, "site summary");
    }

    const esp_err_t err = http_reply_ok(req, json);
    cJSON_free(json);
    return err;
}

static esp_err_t site_refresh_post_handler(httpd_req_t *req)
{
    const esp_err_t err = site_refresh_async();
    if (err == ESP_ERR_INVALID_STATE && !s_initialized) {
        return http_reply_unavailable(req, "site service not ready");
    }
    return http_reply_json(req, 200, "refresh scheduled", "{\"scheduled\":true}");
}

static esp_err_t site_config_put_handler(httpd_req_t *req)
{
    char *body = NULL;
    if (http_read_body(req, &body, NULL) != ESP_OK) {
        return http_reply_bad_request(req, "missing body");
    }

    cJSON *root = sys_json_parse(body, 8);
    free(body);
    if (root == NULL) {
        return http_reply_bad_request(req, "invalid json");
    }

    const cJSON *j_url = cJSON_GetObjectItemCaseSensitive(root, "site_url");
    if (!cJSON_IsString(j_url) || j_url->valuestring == NULL) {
        cJSON_Delete(root);
        return http_reply_bad_request(req, "field 'site_url' is required");
    }

    char url_buf[128];
    strlcpy(url_buf, j_url->valuestring, sizeof(url_buf));
    cJSON_Delete(root);

    const esp_err_t err = site_set_base_url(url_buf);
    if (err != ESP_OK) {
        return http_reply_bad_request(req, "site_url must start with http:// or https://");
    }

    cJSON *resp = cJSON_CreateObject();
    if (resp == NULL) {
        return http_reply_esp_error(req, ESP_ERR_NO_MEM, "site config");
    }
    cJSON_AddStringToObject(resp, "site_url", site_get_base_url());
    char *reply = cJSON_PrintUnformatted(resp);
    cJSON_Delete(resp);
    if (reply == NULL) {
        return http_reply_esp_error(req, ESP_ERR_NO_MEM, "site config");
    }
    const esp_err_t reply_err = http_reply_ok(req, reply);
    cJSON_free(reply);
    return reply_err;
}

esp_err_t site_service_register_http(void)
{
    static const struct {
        const char *path;
        httpd_method_t method;
        http_route_handler_t handler;
    } routes[] = {
        { "/api/v1/site/summary", HTTP_GET,  site_summary_get_handler },
        { "/api/v1/site/refresh", HTTP_POST, site_refresh_post_handler },
        { "/api/v1/site/config",  HTTP_PUT,  site_config_put_handler },
    };

    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
        const esp_err_t err = http_router_register(routes[i].path, routes[i].method,
                                                   routes[i].handler);
        if (err != ESP_OK) {
            SYS_LOGE(TAG, "register %s failed: %s", routes[i].path, esp_err_to_name(err));
            return err;
        }
    }
    return ESP_OK;
}

/* ------------------------------------------------------------------------ */
/* Public API                                                                */
/* ------------------------------------------------------------------------ */

esp_err_t site_refresh_async(void)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    const bool configured = (s_base_url[0] != '\0');
    xSemaphoreGive(s_lock);
    if (!configured) {
        return ESP_ERR_NOT_FOUND;
    }

    if (!site_network_up()) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_awaiting_ip = true;
        xSemaphoreGive(s_lock);
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_refreshing || s_worker_task != NULL) {
        xSemaphoreGive(s_lock);
        return ESP_OK;
    }
    s_refreshing = true;
    const BaseType_t ok = xTaskCreate(site_refresh_worker, "th_site",
                                      SITE_TASK_STACK, NULL, SITE_TASK_PRIO, &s_worker_task);
    if (ok != pdPASS) {
        s_refreshing = false;
        s_worker_task = NULL;
        xSemaphoreGive(s_lock);
        SYS_LOGE(TAG, "failed to create site worker task");
        return ESP_ERR_NO_MEM;
    }
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

bool site_is_refreshing(void)
{
    if (!s_initialized || s_lock == NULL) {
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const bool r = s_refreshing;
    xSemaphoreGive(s_lock);
    return r;
}

uint32_t site_data_version(void)
{
    if (!s_initialized || s_lock == NULL) {
        return 0;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const uint32_t v = s_version;
    xSemaphoreGive(s_lock);
    return v;
}

esp_err_t site_get_summary(site_summary_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    if (!s_initialized || s_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(out->username, s_gh.username, sizeof(out->username));
    out->gh_total = s_gh.total;
    out->gh_today = s_gh.today_count;
    out->gh_streak_current = s_gh.streak_current;
    out->gh_active_days = s_gh.active_days;
    out->gh_valid = s_gh.valid;

    out->blog_total = s_blog.total_posts;
    if (s_blog.valid && s_blog.post_count > 0) {
        strlcpy(out->latest_title, s_blog.posts[0].title, sizeof(out->latest_title));
        utf8_trim_incomplete_tail(out->latest_title);
        strlcpy(out->latest_date, s_blog.posts[0].date, sizeof(out->latest_date));
    }
    out->blog_valid = s_blog.valid;
    out->refreshing = s_refreshing;
    out->last_update_ts = (s_gh.update_ts > s_blog.update_ts) ? s_gh.update_ts : s_blog.update_ts;
    out->version = s_version;
    xSemaphoreGive(s_lock);

    return (out->gh_valid || out->blog_valid) ? ESP_OK : ESP_ERR_NOT_FOUND;
}

esp_err_t site_get_github(site_github_data_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_initialized || s_lock == NULL) {
        memset(out, 0, sizeof(*out));
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_gh;
    xSemaphoreGive(s_lock);
    return out->valid ? ESP_OK : ESP_ERR_NOT_FOUND;
}

esp_err_t site_get_blog(site_blog_data_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_initialized || s_lock == NULL) {
        memset(out, 0, sizeof(*out));
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_blog;
    xSemaphoreGive(s_lock);
    return out->valid ? ESP_OK : ESP_ERR_NOT_FOUND;
}

bool site_has_avatar(void)
{
    if (!s_initialized || s_lock == NULL) {
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const bool has = s_avatar_valid;
    xSemaphoreGive(s_lock);
    return has;
}

esp_err_t site_get_avatar_rgb565(uint8_t *out_buf, size_t buf_len,
                                 uint16_t *out_w, uint16_t *out_h)
{
    if (out_buf == NULL || buf_len < SITE_AVATAR_BYTES) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_initialized || s_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const bool has = s_avatar_valid;
    if (has) {
        memcpy(out_buf, s_avatar_rgb565, SITE_AVATAR_BYTES);
    }
    xSemaphoreGive(s_lock);
    if (!has) {
        return ESP_ERR_NOT_FOUND;
    }
    if (out_w != NULL) {
        *out_w = SITE_AVATAR_SIZE;
    }
    if (out_h != NULL) {
        *out_h = SITE_AVATAR_SIZE;
    }
    return ESP_OK;
}

const char *site_get_base_url(void)
{
    return s_base_url;
}

esp_err_t site_set_base_url(const char *url)
{
    char norm[128];
    const esp_err_t err = normalize_base_url(url, norm, sizeof(norm));
    if (err != ESP_OK) {
        return err;
    }
    if (s_lock != NULL) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    strlcpy(s_base_url, norm, sizeof(s_base_url));
    if (s_lock != NULL) {
        xSemaphoreGive(s_lock);
    }
    (void)sys_config_set_str(SYS_KEY_SITE_URL, norm);
    SYS_LOGI(TAG, "base URL set to %s", norm);
    (void)site_refresh_async();
    return ESP_OK;
}

esp_err_t site_service_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    if (s_lock == NULL) {
        return ESP_ERR_NO_MEM;
    }

    char stored[128] = { 0 };
    if (sys_config_get_str(SYS_KEY_SITE_URL, stored, sizeof(stored)) == ESP_OK) {
        if (normalize_base_url(stored, s_base_url, sizeof(s_base_url)) != ESP_OK) {
            strlcpy(s_base_url, SITE_DEFAULT_BASE_URL, sizeof(s_base_url));
        }
    } else {
        strlcpy(s_base_url, SITE_DEFAULT_BASE_URL, sizeof(s_base_url));
    }

    s_initialized = true;
    load_caches_at_boot();

    const esp_err_t http_err = site_service_register_http();
    if (http_err != ESP_OK) {
        SYS_LOGW(TAG, "HTTP routes unavailable: %s", esp_err_to_name(http_err));
    }

    const esp_timer_create_args_t timer_args = {
        .callback = refresh_timer_cb,
        .arg = NULL,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "th_site",
    };
    if (esp_timer_create(&timer_args, &s_timer) == ESP_OK) {
        (void)esp_timer_start_periodic(s_timer, (uint64_t)SITE_DEFAULT_INTERVAL_S * 1000000ULL);
    }

    s_had_ip = site_network_up();
    const esp_err_t wifi_sub = sys_event_subscribe(WIFI_MGR_EVENT, ESP_EVENT_ANY_ID,
                                                   on_wifi_event, NULL, NULL);
    if (wifi_sub != ESP_OK) {
        SYS_LOGW(TAG, "cannot subscribe to WiFi events: %s", esp_err_to_name(wifi_sub));
    }

    if (s_base_url[0] != '\0') {
        if (s_had_ip) {
            (void)site_refresh_async();
        } else {
            s_awaiting_ip = true;
        }
        SYS_LOGI(TAG, "ready (url=%s, interval=%d s)", s_base_url, SITE_DEFAULT_INTERVAL_S);
    } else {
        SYS_LOGI(TAG, "ready (unconfigured; set site_url via Web/API)");
    }
    return ESP_OK;
}
