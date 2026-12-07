/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file word_service.c
 * @brief Self-maintained SD-card wordbook engine (.jsonl / legacy .json),
 *        PSRAM offset indexer (up to 12,000 words), cross-book spelling-keyed
 *        SSP-MMC memory store, same-session re-queue, personal notebook, and
 *        desktop push / SSE sync.
 */

#include "word_service.h"
#include "word_default_book.h"
#include "word_ssp.h"

#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "cJSON.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "storage_manager.h"
#include "sys_utils.h"

static const char *TAG = "word_service";

ESP_EVENT_DEFINE_BASE(WORD_EVENT);

#define WORD_DIR              "words"
#define WORD_MEMORY_FILE      "words/memory.json"
#define WORD_LEGACY_PROG_FILE "words/progress.json"
#define WORD_HISTORY_FILE     "words/review_log.jsonl"
#define WORD_NOTEBOOK_FILE    "words/" WORD_NOTEBOOK_NAME ".jsonl"

#define WORD_QUEUE_CAP        512
#define WORD_CARD_CACHE_SLOTS 16
#define WORD_MEM_MAX          16384
#define WORD_NB_MAX           2048
#define WORD_LEGACY_MAX       2000
#define WORD_LINE_BUF_SIZE    2048
#define WORD_REQUEUE_MAX      3
#define WORD_HIST_PENDING_MAX 24

#define WORD_BOOK_TASK_STACK  4608
#define WORD_BOOK_TASK_PRIO   1
#define WORD_SAVE_TASK_STACK  4608
#define WORD_SAVE_TASK_PRIO   3
#define WORD_SAVE_DEBOUNCE_MS 600

#define WORD_OFFSET_LEGACY    0xFFFFFFFFu

/* ------------------------------------------------------------------------ */
/* Data structures (all bulk tables live in PSRAM)                           */
/* ------------------------------------------------------------------------ */

typedef struct {
    uint32_t id;
    uint32_t offset;         /* byte offset in .jsonl, or WORD_OFFSET_LEGACY */
    uint16_t line_len;
    uint32_t hash;           /* FNV-1a of lowercase spelling */
    char     spelling[32];   /* truncated lowercase spelling for fast match */
} word_index_t;

typedef struct {
    uint32_t hash;
    char     spelling[WORD_SPELLING_MAX]; /* lowercase normalized */
    uint8_t  level;
    uint8_t  last_result;
    uint8_t  difficulty;
    uint16_t review_count;
    float    halflife;
    int64_t  next_review_ts;
    int64_t  reviewed_at;
} word_mem_entry_t;

typedef struct {
    uint32_t idx;
    uint8_t  requeue_count;
    bool     is_requeue;
} word_queue_slot_t;

typedef struct {
    uint32_t book_gen;
    uint32_t idx;
    bool     valid;
    word_item_t item;
} word_cache_slot_t;

typedef struct {
    uint32_t hash;
    char     spelling[WORD_SPELLING_MAX];
} word_nb_key_t;

/* ------------------------------------------------------------------------ */
/* Module state                                                              */
/* ------------------------------------------------------------------------ */

static bool s_initialized;
static StaticSemaphore_t s_lock_buf;
static SemaphoreHandle_t s_lock;

static word_book_state_t s_book_state = WORD_BOOK_LOADING;
static esp_err_t s_book_error = ESP_OK;
static uint32_t s_book_gen;

static char s_book[WORD_BOOK_NAME_MAX] = WORD_DEFAULT_BOOK;
static char s_book_title[WORD_BOOK_TITLE_MAX] = WORD_DEFAULT_BOOK;
static char s_book_relpath[96];
static bool s_book_is_jsonl;

static word_index_t *s_index;
static size_t s_count;
static word_item_t *s_legacy_items; /* non-NULL only for legacy .json books */

static word_cache_slot_t *s_card_cache;
static uint32_t s_cache_clock;

/* Global cross-book spelling-keyed memory store */
static word_mem_entry_t *s_mem;
static size_t s_mem_count;
static size_t s_mem_cap;
static int32_t *s_mem_ht;
static size_t s_mem_ht_cap; /* power of 2 */
static bool s_mem_loaded;

/* Personal notebook membership index */
static word_nb_key_t *s_nb_keys;
static size_t s_nb_count;

/*
 * 生词本文件的「读全文 → 改 → 整文件写回」事务锁。
 *
 * 为什么不用 s_lock：nb_refresh_index() 在事务结束后要拿 s_lock 重建索引，
 * 而且查询路径（word_notebook_contains / hydrate_index）也会拿 s_lock。
 * 如果事务用 s_lock 包住，s_lock 就会在 storage_*（storage 的 s_io_lock）
 * 之外再被持有，锁序变成 s_lock -> storage；而别处若反序就会死锁。
 * 这里用一把**独立**的 notebook 锁，锁序固定为
 *
 *     s_nb_lock -> (storage 的 s_io_lock)        事务内
 *     s_nb_lock 释放后 -> s_lock                 重建索引
 *
 * 全仓没有任何路径在持有 storage 锁 / s_lock 时去拿 s_nb_lock，
 * 所以不会形成锁序环。
 *
 * 并发来源：page_word 每次点击新建的任务、httpd、AI 工具任务。
 * 之前全程无锁，两个 upsert 同时「读 → 追加 → 整文件覆盖」会丢掉后写的
 * 那一条（整文件覆盖），这就是这里要堵的洞。
 */
static StaticSemaphore_t s_nb_lock_buf;
static SemaphoreHandle_t s_nb_lock;

/* Today's session queue */
static word_queue_slot_t *s_queue;
static size_t s_queue_len;
static size_t s_queue_pos;
static word_queue_slot_t s_last_served;
static bool s_have_last_served;

/* Push-to-desktop card */
static EXT_RAM_BSS_ATTR word_item_t s_pushed_card;
static bool s_pushed_valid;
static bool s_pushed_speak;

/* Aggregates & quotas */
static uint32_t s_daily_new = CONFIG_TODOHELPER_WORD_DAILY_COUNT;
static uint32_t s_daily_review_max = WORD_DEFAULT_REVIEW_MAX;
static uint32_t s_known_total;
static uint32_t s_fuzzy_total;
static uint32_t s_unknown_total;

/* Deferred writer & pending review log ring */
static TaskHandle_t s_save_task;
static StaticSemaphore_t s_save_lock_buf;
static SemaphoreHandle_t s_save_lock;

static word_review_log_entry_t *s_hist_pending;
static size_t s_hist_pending_count;

/* Background reload coalescing */
static volatile bool s_loader_running;
static volatile bool s_loader_again;

/* ------------------------------------------------------------------------ */
/* PSRAM & string helpers                                                    */
/* ------------------------------------------------------------------------ */

static void *psram_malloc(size_t sz)
{
    return heap_caps_malloc_prefer(sz ? sz : 1, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
}

static void *psram_calloc(size_t n, size_t sz)
{
    return heap_caps_calloc_prefer(n ? n : 1, sz ? sz : 1, 2,
                                   MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
}

static uint32_t fnv1a_lower(const char *s, char *out_lower, size_t out_sz)
{
    uint32_t h = 2166136261u;
    size_t i = 0;
    if (s != NULL) {
        while (*s == ' ' || *s == '\t') {
            s++;
        }
        while (*s != '\0') {
            unsigned char c = (unsigned char)tolower((unsigned char)*s);
            h ^= c;
            h *= 16777619u;
            if (out_lower != NULL && i + 1 < out_sz) {
                out_lower[i++] = (char)c;
            }
            s++;
        }
        while (i > 0 && (out_lower[i - 1] == ' ' || out_lower[i - 1] == '\t')) {
            i--;
        }
    }
    if (out_lower != NULL && out_sz > 0) {
        out_lower[i] = '\0';
        /* Re-hash trimmed string if trailing spaces were removed. */
        h = 2166136261u;
        for (size_t j = 0; j < i; j++) {
            h ^= (unsigned char)out_lower[j];
            h *= 16777619u;
        }
    }
    return h;
}

static int64_t now_stamp(void)
{
    const int64_t ts = sys_time_ts();
    return (ts > 0) ? ts : (sys_time_ms() / 1000);
}

static int64_t day_start_stamp(void)
{
    const int64_t ts = sys_time_ts();
    if (ts <= 0) {
        return 0;
    }
    return (ts / 86400) * 86400;
}

static uint32_t current_day_key(void)
{
    time_t now = 0;
    time(&now);
    if (now < 1700000000) {
        return 0;
    }
    struct tm t;
    localtime_r(&now, &t);
    return (uint32_t)((t.tm_year + 1900) * 10000 + (t.tm_mon + 1) * 100 + t.tm_mday);
}

static void record_daily_activity(void)
{
    const uint32_t today = current_day_key();
    if (today == 0) {
        return;
    }

    int32_t saved_tday = 0;
    int32_t saved_tcnt = 0;
    (void)sys_config_get_i32(SYS_KEY_WORD_TDATE, &saved_tday);
    (void)sys_config_get_i32(SYS_KEY_WORD_TCOUNT, &saved_tcnt);
    if ((uint32_t)saved_tday == today) {
        saved_tcnt++;
    } else {
        saved_tcnt = 1;
        (void)sys_config_set_i32(SYS_KEY_WORD_TDATE, (int32_t)today);
    }
    (void)sys_config_set_i32(SYS_KEY_WORD_TCOUNT, saved_tcnt);

    int32_t last_day = 0;
    int32_t streak = 0;
    (void)sys_config_get_i32(SYS_KEY_WORD_LASTDAY, &last_day);
    (void)sys_config_get_i32(SYS_KEY_WORD_STREAK, &streak);
    if ((uint32_t)last_day != today) {
        time_t now = 0;
        time(&now);
        time_t yest_t = now - 86400;
        struct tm yt;
        localtime_r(&yest_t, &yt);
        const uint32_t yest = (uint32_t)((yt.tm_year + 1900) * 10000 +
                                         (yt.tm_mon + 1) * 100 + yt.tm_mday);
        if ((uint32_t)last_day == yest && streak > 0) {
            streak++;
        } else {
            streak = 1;
        }
        (void)sys_config_set_i32(SYS_KEY_WORD_LASTDAY, (int32_t)today);
        (void)sys_config_set_i32(SYS_KEY_WORD_STREAK, streak);
    }
}

uint32_t word_get_streak_days(void)
{
    int32_t streak = 0;
    int32_t last_day = 0;
    (void)sys_config_get_i32(SYS_KEY_WORD_STREAK, &streak);
    (void)sys_config_get_i32(SYS_KEY_WORD_LASTDAY, &last_day);
    if (streak <= 0) {
        return 0;
    }
    const uint32_t today = current_day_key();
    if (today == 0 || (uint32_t)last_day == today) {
        return (uint32_t)streak;
    }
    time_t now = 0;
    time(&now);
    time_t yest_t = now - 86400;
    struct tm yt;
    localtime_r(&yest_t, &yt);
    const uint32_t yest = (uint32_t)((yt.tm_year + 1900) * 10000 +
                                     (yt.tm_mon + 1) * 100 + yt.tm_mday);
    return ((uint32_t)last_day == yest) ? (uint32_t)streak : 0;
}

uint32_t word_get_today_reviewed(void)
{
    const uint32_t today = current_day_key();
    if (today == 0) {
        return 0;
    }
    int32_t saved_tday = 0;
    int32_t saved_tcnt = 0;
    (void)sys_config_get_i32(SYS_KEY_WORD_TDATE, &saved_tday);
    (void)sys_config_get_i32(SYS_KEY_WORD_TCOUNT, &saved_tcnt);
    return ((uint32_t)saved_tday == today && saved_tcnt > 0) ? (uint32_t)saved_tcnt : 0;
}

bool word_book_name_valid(const char *name)
{
    if (name == NULL || name[0] == '\0') {
        return false;
    }
    size_t len = 0;
    for (const char *p = name; *p != '\0'; p++) {
        const unsigned char c = (unsigned char)*p;
        if (!(isalnum(c) || c == '_' || c == '-')) {
            return false;
        }
        if (++len >= WORD_BOOK_NAME_MAX) {
            return false;
        }
    }
    /* Reserved internal filenames */
    if (strcmp(name, "memory") == 0 || strcmp(name, "progress") == 0 ||
        strcmp(name, "review_log") == 0) {
        return false;
    }
    return true;
}

const char *word_review_name(word_review_result_t result)
{
    switch (result) {
    case WORD_REVIEW_KNOWN:   return "known";
    case WORD_REVIEW_FUZZY:   return "fuzzy";
    case WORD_REVIEW_UNKNOWN:
    default:                  return "unknown";
    }
}

bool word_review_from_name(const char *name, word_review_result_t *out)
{
    if (name == NULL || out == NULL) {
        return false;
    }
    if (strcmp(name, "known") == 0) {
        *out = WORD_REVIEW_KNOWN;
    } else if (strcmp(name, "fuzzy") == 0) {
        *out = WORD_REVIEW_FUZZY;
    } else if (strcmp(name, "unknown") == 0) {
        *out = WORD_REVIEW_UNKNOWN;
    } else {
        return false;
    }
    return true;
}

static void book_set_state(word_book_state_t state, esp_err_t err)
{
    __atomic_store_n(&s_book_error, err, __ATOMIC_RELEASE);
    __atomic_store_n(&s_book_state, state, __ATOMIC_RELEASE);
}

static esp_err_t book_guard(void)
{
    switch (__atomic_load_n(&s_book_state, __ATOMIC_ACQUIRE)) {
    case WORD_BOOK_READY:   return ESP_OK;
    case WORD_BOOK_LOADING: return ESP_ERR_NOT_FINISHED;
    case WORD_BOOK_FAILED:
    default:                return ESP_ERR_INVALID_STATE;
    }
}

static bool book_settled(void)
{
    return __atomic_load_n(&s_book_state, __ATOMIC_ACQUIRE) != WORD_BOOK_LOADING;
}

/* ------------------------------------------------------------------------ */
/* PSRAM dynamic string builder (avoids cJSON DOM explosion on big exports)  */
/* ------------------------------------------------------------------------ */

typedef struct {
    char  *buf;
    size_t len;
    size_t cap;
    bool   oom;
} sb_t;

static void sb_init(sb_t *sb, size_t initial_cap)
{
    sb->buf = (char *)psram_malloc(initial_cap);
    sb->len = 0;
    sb->cap = sb->buf ? initial_cap : 0;
    sb->oom = (sb->buf == NULL);
    if (sb->buf != NULL) {
        sb->buf[0] = '\0';
    }
}

static void sb_reserve(sb_t *sb, size_t extra)
{
    if (sb->oom) {
        return;
    }
    if (sb->len + extra + 1 <= sb->cap) {
        return;
    }
    size_t ncap = sb->cap ? sb->cap * 2 : 1024;
    while (ncap < sb->len + extra + 1) {
        ncap *= 2;
    }
    char *nbuf = (char *)psram_malloc(ncap);
    if (nbuf == NULL) {
        sb->oom = true;
        return;
    }
    if (sb->buf != NULL) {
        memcpy(nbuf, sb->buf, sb->len + 1);
        heap_caps_free(sb->buf);
    }
    sb->buf = nbuf;
    sb->cap = ncap;
}

static void sb_append_mem(sb_t *sb, const char *s, size_t n)
{
    sb_reserve(sb, n);
    if (sb->oom) {
        return;
    }
    memcpy(sb->buf + sb->len, s, n);
    sb->len += n;
    sb->buf[sb->len] = '\0';
}

static void sb_append(sb_t *sb, const char *s)
{
    sb_append_mem(sb, s, strlen(s));
}

static void sb_append_json_str(sb_t *sb, const char *s)
{
    sb_append_mem(sb, "\"", 1);
    if (s != NULL) {
        for (const unsigned char *p = (const unsigned char *)s; *p != '\0'; p++) {
            switch (*p) {
            case '"':  sb_append_mem(sb, "\\\"", 2); break;
            case '\\': sb_append_mem(sb, "\\\\", 2); break;
            case '\n': sb_append_mem(sb, "\\n", 2);  break;
            case '\r': sb_append_mem(sb, "\\r", 2);  break;
            case '\t': sb_append_mem(sb, "\\t", 2);  break;
            default:
                if (*p < 0x20) {
                    char esc[8];
                    snprintf(esc, sizeof(esc), "\\u%04x", (unsigned)*p);
                    sb_append(sb, esc);
                } else {
                    sb_append_mem(sb, (const char *)p, 1);
                }
                break;
            }
        }
    }
    sb_append_mem(sb, "\"", 1);
}

/* ------------------------------------------------------------------------ */
/* Global cross-book spelling-keyed memory table (caller holds s_lock)       */
/* ------------------------------------------------------------------------ */

static void mem_ht_rebuild_locked(size_t new_cap)
{
    int32_t *ht = (int32_t *)psram_malloc(new_cap * sizeof(int32_t));
    if (ht == NULL) {
        return;
    }
    for (size_t i = 0; i < new_cap; i++) {
        ht[i] = -1;
    }
    const size_t mask = new_cap - 1;
    for (size_t i = 0; i < s_mem_count; i++) {
        size_t slot = s_mem[i].hash & mask;
        while (ht[slot] >= 0) {
            slot = (slot + 1) & mask;
        }
        ht[slot] = (int32_t)i;
    }
    heap_caps_free(s_mem_ht);
    s_mem_ht = ht;
    s_mem_ht_cap = new_cap;
}

static word_mem_entry_t *mem_find_locked(const char *spelling_any, uint32_t known_hash)
{
    if (s_mem_count == 0 || s_mem_ht == NULL || s_mem_ht_cap == 0 || spelling_any == NULL) {
        return NULL;
    }
    char lower[WORD_SPELLING_MAX];
    const uint32_t h = (known_hash != 0) ? known_hash : fnv1a_lower(spelling_any, lower, sizeof(lower));
    if (known_hash != 0) {
        (void)fnv1a_lower(spelling_any, lower, sizeof(lower));
    }
    const size_t mask = s_mem_ht_cap - 1;
    size_t slot = h & mask;
    while (s_mem_ht[slot] >= 0) {
        word_mem_entry_t *e = &s_mem[s_mem_ht[slot]];
        if (e->hash == h && strcmp(e->spelling, lower) == 0) {
            return e;
        }
        slot = (slot + 1) & mask;
    }
    return NULL;
}

static word_mem_entry_t *mem_get_or_create_locked(const char *spelling_any)
{
    char lower[WORD_SPELLING_MAX];
    const uint32_t h = fnv1a_lower(spelling_any, lower, sizeof(lower));
    if (lower[0] == '\0') {
        return NULL;
    }
    word_mem_entry_t *existing = mem_find_locked(lower, h);
    if (existing != NULL) {
        return existing;
    }
    if (s_mem_count >= WORD_MEM_MAX) {
        return NULL;
    }
    if (s_mem_count >= s_mem_cap) {
        size_t ncap = (s_mem_cap == 0) ? 256 : s_mem_cap * 2;
        if (ncap > WORD_MEM_MAX) {
            ncap = WORD_MEM_MAX;
        }
        word_mem_entry_t *narr = (word_mem_entry_t *)psram_calloc(ncap, sizeof(word_mem_entry_t));
        if (narr == NULL) {
            return NULL;
        }
        if (s_mem != NULL) {
            memcpy(narr, s_mem, s_mem_count * sizeof(word_mem_entry_t));
            heap_caps_free(s_mem);
        }
        s_mem = narr;
        s_mem_cap = ncap;
    }
    if (s_mem_ht_cap == 0 || (s_mem_count + 1) * 10 >= s_mem_ht_cap * 6) {
        size_t hcap = (s_mem_ht_cap == 0) ? 512 : s_mem_ht_cap * 2;
        while ((s_mem_count + 1) * 10 >= hcap * 6) {
            hcap *= 2;
        }
        mem_ht_rebuild_locked(hcap);
    }
    if (s_mem_ht == NULL) {
        return NULL;
    }

    const size_t idx = s_mem_count++;
    word_mem_entry_t *e = &s_mem[idx];
    memset(e, 0, sizeof(*e));
    e->hash = h;
    strlcpy(e->spelling, lower, sizeof(e->spelling));
    e->difficulty = WORD_SSP_D_DEFAULT;

    const size_t mask = s_mem_ht_cap - 1;
    size_t slot = h & mask;
    while (s_mem_ht[slot] >= 0) {
        slot = (slot + 1) & mask;
    }
    s_mem_ht[slot] = (int32_t)idx;
    return e;
}

static void apply_mem_to_item_locked(word_item_t *item)
{
    word_mem_entry_t *m = mem_find_locked(item->spelling, 0);
    if (m != NULL) {
        item->level = m->level;
        item->difficulty = m->difficulty;
        item->halflife = m->halflife;
        item->review_count = m->review_count;
        item->next_review_ts = m->next_review_ts;
        item->reviewed_at = m->reviewed_at;
    } else {
        item->level = 0;
        item->difficulty = WORD_SSP_D_DEFAULT;
        item->halflife = 0.0f;
        item->review_count = 0;
        item->next_review_ts = 0;
        item->reviewed_at = 0;
    }
}

/* ------------------------------------------------------------------------ */
/* Personal notebook membership index                                        */
/* ------------------------------------------------------------------------ */

static bool nb_contains_locked(const char *spelling)
{
    if (s_nb_keys == NULL || s_nb_count == 0 || spelling == NULL) {
        return false;
    }
    char lower[WORD_SPELLING_MAX];
    const uint32_t h = fnv1a_lower(spelling, lower, sizeof(lower));
    for (size_t i = 0; i < s_nb_count; i++) {
        if (s_nb_keys[i].hash == h && strcmp(s_nb_keys[i].spelling, lower) == 0) {
            return true;
        }
    }
    return false;
}

static void nb_refresh_index(void)
{
    if (!storage_available()) {
        return;
    }
    char abspath[192];
    if (storage_abspath(WORD_NOTEBOOK_FILE, abspath, sizeof(abspath)) != ESP_OK) {
        return;
    }
    FILE *fp = fopen(abspath, "r");
    if (fp == NULL) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_nb_count = 0;
        xSemaphoreGive(s_lock);
        return;
    }

    char *line = (char *)psram_malloc(WORD_LINE_BUF_SIZE);
    word_nb_key_t *keys = (word_nb_key_t *)psram_calloc(WORD_NB_MAX, sizeof(word_nb_key_t));
    size_t count = 0;
    if (line != NULL && keys != NULL) {
        while (count < WORD_NB_MAX && fgets(line, WORD_LINE_BUF_SIZE, fp) != NULL) {
            cJSON *obj = sys_json_parse(line, 12);
            if (obj == NULL) {
                continue;
            }
            if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(obj, "_meta"))) {
                cJSON_Delete(obj);
                continue;
            }
            const cJSON *sp = cJSON_GetObjectItemCaseSensitive(obj, "spelling");
            if (cJSON_IsString(sp) && sp->valuestring[0] != '\0') {
                keys[count].hash = fnv1a_lower(sp->valuestring, keys[count].spelling,
                                               sizeof(keys[count].spelling));
                if (keys[count].spelling[0] != '\0') {
                    count++;
                }
            }
            cJSON_Delete(obj);
        }
    }
    fclose(fp);
    heap_caps_free(line);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    heap_caps_free(s_nb_keys);
    s_nb_keys = keys;
    s_nb_count = count;
    xSemaphoreGive(s_lock);
}

bool word_notebook_contains(const char *spelling)
{
    if (!s_initialized || spelling == NULL) {
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const bool found = nb_contains_locked(spelling);
    xSemaphoreGive(s_lock);
    return found;
}

size_t word_notebook_count(void)
{
    if (!s_initialized) {
        return 0;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const size_t n = s_nb_count;
    xSemaphoreGive(s_lock);
    return n;
}

static void append_item_jsonl(sb_t *sb, const word_item_t *it)
{
    char head[48];
    snprintf(head, sizeof(head), "{\"id\":%lu,\"spelling\":", (unsigned long)it->id);
    sb_append(sb, head);
    sb_append_json_str(sb, it->spelling);
    sb_append(sb, ",\"phonetic\":");
    sb_append_json_str(sb, it->phonetic);
    sb_append(sb, ",\"meaning\":");
    sb_append_json_str(sb, it->meaning);
    sb_append(sb, ",\"example\":");
    sb_append_json_str(sb, it->example);
    if (it->example_cn[0] != '\0') {
        sb_append(sb, ",\"example_cn\":");
        sb_append_json_str(sb, it->example_cn);
    }
    if (it->note[0] != '\0') {
        sb_append(sb, ",\"note\":");
        sb_append_json_str(sb, it->note);
    }
    sb_append(sb, "}\n");
}

static void parse_item_fields(const cJSON *obj, uint32_t fallback_id, word_item_t *out)
{
    memset(out, 0, sizeof(*out));
    const cJSON *f = cJSON_GetObjectItemCaseSensitive(obj, "id");
    out->id = (cJSON_IsNumber(f) && f->valuedouble > 0) ? (uint32_t)f->valuedouble : fallback_id;

    if ((f = cJSON_GetObjectItemCaseSensitive(obj, "spelling")) != NULL && cJSON_IsString(f)) {
        strlcpy(out->spelling, f->valuestring, sizeof(out->spelling));
    }
    if ((f = cJSON_GetObjectItemCaseSensitive(obj, "phonetic")) != NULL && cJSON_IsString(f)) {
        strlcpy(out->phonetic, f->valuestring, sizeof(out->phonetic));
    }
    if ((f = cJSON_GetObjectItemCaseSensitive(obj, "meaning")) != NULL && cJSON_IsString(f)) {
        strlcpy(out->meaning, f->valuestring, sizeof(out->meaning));
    }
    if ((f = cJSON_GetObjectItemCaseSensitive(obj, "example")) != NULL && cJSON_IsString(f)) {
        strlcpy(out->example, f->valuestring, sizeof(out->example));
    }
    if ((f = cJSON_GetObjectItemCaseSensitive(obj, "example_cn")) != NULL && cJSON_IsString(f)) {
        strlcpy(out->example_cn, f->valuestring, sizeof(out->example_cn));
    }
    if ((f = cJSON_GetObjectItemCaseSensitive(obj, "note")) != NULL && cJSON_IsString(f)) {
        strlcpy(out->note, f->valuestring, sizeof(out->note));
    }
}

static esp_err_t ensure_notebook_exists(void)
{
    if (!storage_available()) {
        return ESP_ERR_INVALID_STATE;
    }
    char abspath[192];
    if (storage_abspath(WORD_NOTEBOOK_FILE, abspath, sizeof(abspath)) != ESP_OK) {
        return ESP_FAIL;
    }
    struct stat st;
    if (stat(abspath, &st) == 0 && st.st_size > 0) {
        return ESP_OK;
    }
    static const char kMeta[] =
        "{\"_meta\":true,\"title\":\"我的生词本\",\"lang\":\"en\",\"version\":2}\n";
    return storage_write_file(WORD_NOTEBOOK_FILE, kMeta, sizeof(kMeta) - 1);
}

esp_err_t word_notebook_upsert(const word_item_t *item)
{
    if (!s_initialized || item == NULL || item->spelling[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    if (!storage_available()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_nb_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    char target_lower[WORD_SPELLING_MAX];
    (void)fnv1a_lower(item->spelling, target_lower, sizeof(target_lower));

    char abspath[192];
    if (storage_abspath(WORD_NOTEBOOK_FILE, abspath, sizeof(abspath)) != ESP_OK) {
        return ESP_FAIL;
    }

    /*
     * 事务开始：从 ensure_notebook_exists() 到 storage_write_file() 全部在锁内。
     * 事务里会 malloc（sb 缓冲、行缓冲）：数量小、只阻塞自己，不等待别的
     * 任务；任何一条失败路径都走 done，文件保持不动。
     */
    if (xSemaphoreTake(s_nb_lock, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_INVALID_STATE;
    }

    (void)ensure_notebook_exists();

    sb_t sb;
    sb_init(&sb, 4096);
    char *line = NULL;
    word_item_t *cur = NULL;
    esp_err_t err = ESP_OK;

    if (sb.oom) {
        err = ESP_ERR_NO_MEM;
        goto done;
    }
    sb_append(&sb, "{\"_meta\":true,\"title\":\"我的生词本\",\"lang\":\"en\",\"version\":2}\n");

    line = (char *)psram_malloc(WORD_LINE_BUF_SIZE);
    cur = (word_item_t *)psram_malloc(sizeof(word_item_t));
    if (line == NULL || cur == NULL) {
        err = ESP_ERR_NO_MEM;
        goto done;
    }

    uint32_t next_id = 1;
    bool replaced = false;
    FILE *fp = fopen(abspath, "r");
    if (fp != NULL) {
        while (fgets(line, WORD_LINE_BUF_SIZE, fp) != NULL) {
            cJSON *obj = sys_json_parse(line, 12);
            if (obj == NULL) {
                continue;
            }
            if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(obj, "_meta"))) {
                cJSON_Delete(obj);
                continue;
            }
            parse_item_fields(obj, next_id, cur);
            cJSON_Delete(obj);
            if (cur->spelling[0] == '\0') {
                continue;
            }
            char cur_lower[WORD_SPELLING_MAX];
            (void)fnv1a_lower(cur->spelling, cur_lower, sizeof(cur_lower));
            if (strcmp(cur_lower, target_lower) == 0) {
                *cur = *item;
                cur->id = next_id++;
                append_item_jsonl(&sb, cur);
                replaced = true;
            } else {
                cur->id = next_id++;
                append_item_jsonl(&sb, cur);
            }
        }
        fclose(fp);
    }

    if (!replaced && err == ESP_OK) {
        *cur = *item;
        cur->id = next_id++;
        append_item_jsonl(&sb, cur);
    }

    if (err == ESP_OK && sb.oom) {
        err = ESP_ERR_NO_MEM;
    }
    if (err == ESP_OK) {
        err = storage_write_file(WORD_NOTEBOOK_FILE, sb.buf, sb.len);
    }

done:
    heap_caps_free(sb.buf);
    heap_caps_free(line);
    heap_caps_free(cur);
    xSemaphoreGive(s_nb_lock);

    if (err != ESP_OK) {
        /* OOM / 写失败：文件没被动过，调用方可以重试。 */
        return err;
    }

    /*
     * 索引重建、事件、notify 都放在锁外：它们要拿 s_lock / 事件锁，可能被
     * 别的任务持有；在事务锁里做只会无谓地拉长临界区。
     */
    nb_refresh_index();
    (void)sys_event_post_to(WORD_EVENT, WORD_EVENT_BOOKS_CHANGED, NULL, 0);
    (void)sys_notify("word_updated", "{\"reason\":\"notebook\"}");

    if (strcmp(s_book, WORD_NOTEBOOK_NAME) == 0) {
        (void)word_reload_async();
    }
    return ESP_OK;
}

esp_err_t word_notebook_remove(const char *spelling)
{
    if (!s_initialized || spelling == NULL || spelling[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    if (!storage_available()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_nb_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    char target_lower[WORD_SPELLING_MAX];
    (void)fnv1a_lower(spelling, target_lower, sizeof(target_lower));

    char abspath[192];
    if (storage_abspath(WORD_NOTEBOOK_FILE, abspath, sizeof(abspath)) != ESP_OK) {
        return ESP_FAIL;
    }

    /* 事务：读全文 → 去掉目标词 → 整文件写回，见 upsert 的锁序说明。 */
    if (xSemaphoreTake(s_nb_lock, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_INVALID_STATE;
    }

    FILE *fp = fopen(abspath, "r");
    if (fp == NULL) {
        xSemaphoreGive(s_nb_lock);
        return ESP_ERR_NOT_FOUND;
    }

    sb_t sb;
    sb_init(&sb, 4096);
    char *line = (char *)psram_malloc(WORD_LINE_BUF_SIZE);
    word_item_t *cur = (word_item_t *)psram_malloc(sizeof(word_item_t));
    esp_err_t err = ESP_OK;
    if (sb.oom || line == NULL || cur == NULL) {
        fclose(fp);
        err = ESP_ERR_NO_MEM;
        goto done;
    }
    sb_append(&sb, "{\"_meta\":true,\"title\":\"我的生词本\",\"lang\":\"en\",\"version\":2}\n");

    uint32_t next_id = 1;
    bool removed = false;
    while (fgets(line, WORD_LINE_BUF_SIZE, fp) != NULL) {
        cJSON *obj = sys_json_parse(line, 12);
        if (obj == NULL) {
            continue;
        }
        if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(obj, "_meta"))) {
            cJSON_Delete(obj);
            continue;
        }
        parse_item_fields(obj, next_id, cur);
        cJSON_Delete(obj);
        if (cur->spelling[0] == '\0') {
            continue;
        }
        char cur_lower[WORD_SPELLING_MAX];
        (void)fnv1a_lower(cur->spelling, cur_lower, sizeof(cur_lower));
        if (strcmp(cur_lower, target_lower) == 0) {
            removed = true;
            continue;
        }
        cur->id = next_id++;
        append_item_jsonl(&sb, cur);
    }
    fclose(fp);

    if (sb.oom) {
        err = ESP_ERR_NO_MEM;
    } else if (!removed) {
        err = ESP_ERR_NOT_FOUND;
    } else {
        err = storage_write_file(WORD_NOTEBOOK_FILE, sb.buf, sb.len);
    }

done:
    heap_caps_free(sb.buf);
    heap_caps_free(line);
    heap_caps_free(cur);
    xSemaphoreGive(s_nb_lock);

    if (err != ESP_OK) {
        /* OOM / 未找到 / 写失败：文件保持原样。 */
        return err;
    }

    nb_refresh_index();
    (void)sys_event_post_to(WORD_EVENT, WORD_EVENT_BOOKS_CHANGED, NULL, 0);
    (void)sys_notify("word_updated", "{\"reason\":\"notebook\"}");

    if (strcmp(s_book, WORD_NOTEBOOK_NAME) == 0) {
        (void)word_reload_async();
    }
    return ESP_OK;
}

/* ------------------------------------------------------------------------ */
/* Card hydration (16-slot PSRAM LRU cache + fseek single-line read)         */
/* ------------------------------------------------------------------------ */

static void cache_clear_locked(void)
{
    if (s_card_cache != NULL) {
        for (size_t i = 0; i < WORD_CARD_CACHE_SLOTS; i++) {
            s_card_cache[i].valid = false;
        }
    }
}

static esp_err_t hydrate_index(size_t idx, word_item_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    uint32_t offset = 0;
    uint16_t line_len = 0;
    uint32_t word_id = 0;
    uint32_t gen = 0;
    char relpath[96];

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (idx >= s_count || s_index == NULL) {
        xSemaphoreGive(s_lock);
        return ESP_ERR_NOT_FOUND;
    }

    /* Fast path 1: legacy monolithic JSON book already in PSRAM. */
    if (s_index[idx].offset == WORD_OFFSET_LEGACY && s_legacy_items != NULL) {
        *out = s_legacy_items[idx];
        apply_mem_to_item_locked(out);
        out->in_notebook = nb_contains_locked(out->spelling);
        xSemaphoreGive(s_lock);
        return ESP_OK;
    }

    /* Fast path 2: 16-slot LRU cache hit. */
    if (s_card_cache != NULL) {
        for (size_t i = 0; i < WORD_CARD_CACHE_SLOTS; i++) {
            if (s_card_cache[i].valid && s_card_cache[i].book_gen == s_book_gen &&
                s_card_cache[i].idx == idx) {
                *out = s_card_cache[i].item;
                apply_mem_to_item_locked(out);
                out->in_notebook = nb_contains_locked(out->spelling);
                xSemaphoreGive(s_lock);
                return ESP_OK;
            }
        }
    }

    offset = s_index[idx].offset;
    line_len = s_index[idx].line_len;
    word_id = s_index[idx].id;
    gen = s_book_gen;
    strlcpy(relpath, s_book_relpath, sizeof(relpath));
    xSemaphoreGive(s_lock);

    /* Slow path: fseek + read single JSONL line from SD card. */
    char abspath[192];
    if (storage_abspath(relpath, abspath, sizeof(abspath)) != ESP_OK) {
        return ESP_ERR_INVALID_STATE;
    }
    const size_t read_sz = (line_len > 0 && line_len < WORD_LINE_BUF_SIZE)
                               ? (size_t)line_len
                               : (WORD_LINE_BUF_SIZE - 1);
    char *buf = (char *)psram_malloc(read_sz + 1);
    if (buf == NULL) {
        return ESP_ERR_NO_MEM;
    }

    FILE *fp = fopen(abspath, "r");
    if (fp == NULL) {
        heap_caps_free(buf);
        return ESP_ERR_NOT_FOUND;
    }
    if (fseek(fp, (long)offset, SEEK_SET) != 0) {
        fclose(fp);
        heap_caps_free(buf);
        return ESP_FAIL;
    }
    const size_t got = fread(buf, 1, read_sz, fp);
    fclose(fp);
    buf[got] = '\0';

    cJSON *obj = sys_json_parse(buf, 12);
    heap_caps_free(buf);
    if (obj == NULL) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    parse_item_fields(obj, word_id, out);
    cJSON_Delete(obj);
    out->id = word_id;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_card_cache != NULL && gen == s_book_gen) {
        const size_t slot = (s_cache_clock++) % WORD_CARD_CACHE_SLOTS;
        s_card_cache[slot].book_gen = gen;
        s_card_cache[slot].idx = (uint32_t)idx;
        s_card_cache[slot].item = *out;
        s_card_cache[slot].valid = true;
    }
    apply_mem_to_item_locked(out);
    out->in_notebook = nb_contains_locked(out->spelling);
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

/* ------------------------------------------------------------------------ */
/* Memory persistence & migration (words/memory.json)                        */
/* ------------------------------------------------------------------------ */

esp_err_t word_memory_export_json(char **out_json, size_t *out_len)
{
    if (out_json == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *out_json = NULL;
    if (out_len != NULL) {
        *out_len = 0;
    }

    sb_t sb;
    sb_init(&sb, 4096);
    if (sb.oom) {
        return ESP_ERR_NO_MEM;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    char hdr[220];
    snprintf(hdr, sizeof(hdr),
             "{\"version\":2,\"book\":\"%s\",\"daily_new\":%lu,\"daily_review_max\":%lu,"
             "\"known_total\":%lu,\"fuzzy_total\":%lu,\"unknown_total\":%lu,\"items\":{",
             s_book, (unsigned long)s_daily_new, (unsigned long)s_daily_review_max,
             (unsigned long)s_known_total, (unsigned long)s_fuzzy_total,
             (unsigned long)s_unknown_total);
    sb_append(&sb, hdr);

    bool first = true;
    for (size_t i = 0; i < s_mem_count && !sb.oom; i++) {
        const word_mem_entry_t *e = &s_mem[i];
        if (e->review_count == 0 || e->spelling[0] == '\0') {
            continue;
        }
        if (!first) {
            sb_append_mem(&sb, ",", 1);
        }
        first = false;
        sb_append_json_str(&sb, e->spelling);
        char val[160];
        snprintf(val, sizeof(val),
                 ":{\"lv\":%u,\"n\":%u,\"last\":%u,\"d\":%u,\"h\":%.2f,"
                 "\"next\":%lld,\"at\":%lld}",
                 (unsigned)e->level, (unsigned)e->review_count,
                 (unsigned)e->last_result, (unsigned)e->difficulty,
                 (double)e->halflife,
                 (long long)e->next_review_ts, (long long)e->reviewed_at);
        sb_append(&sb, val);
    }
    sb_append(&sb, "}}");
    xSemaphoreGive(s_lock);

    if (sb.oom) {
        heap_caps_free(sb.buf);
        return ESP_ERR_NO_MEM;
    }
    *out_json = sb.buf;
    if (out_len != NULL) {
        *out_len = sb.len;
    }
    return ESP_OK;
}

esp_err_t word_memory_import_json(const char *json, size_t *imported_count)
{
    if (json == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    cJSON *root = sys_json_parse(json, 16);
    if (root == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    size_t merged = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);

    const cJSON *f = cJSON_GetObjectItemCaseSensitive(root, "known_total");
    if (cJSON_IsNumber(f) && (uint32_t)f->valuedouble > s_known_total) {
        s_known_total = (uint32_t)f->valuedouble;
    }
    f = cJSON_GetObjectItemCaseSensitive(root, "fuzzy_total");
    if (cJSON_IsNumber(f) && (uint32_t)f->valuedouble > s_fuzzy_total) {
        s_fuzzy_total = (uint32_t)f->valuedouble;
    }
    f = cJSON_GetObjectItemCaseSensitive(root, "unknown_total");
    if (cJSON_IsNumber(f) && (uint32_t)f->valuedouble > s_unknown_total) {
        s_unknown_total = (uint32_t)f->valuedouble;
    }

    const cJSON *items = cJSON_GetObjectItemCaseSensitive(root, "items");
    if (cJSON_IsObject(items)) {
        const cJSON *entry = NULL;
        cJSON_ArrayForEach(entry, items) {
            if (!cJSON_IsObject(entry) || entry->string == NULL || entry->string[0] == '\0') {
                continue;
            }
            const cJSON *at_j = cJSON_GetObjectItemCaseSensitive(entry, "at");
            const cJSON *n_j = cJSON_GetObjectItemCaseSensitive(entry, "n");
            const int64_t in_at = cJSON_IsNumber(at_j) ? (int64_t)at_j->valuedouble : 0;
            const uint16_t in_n = cJSON_IsNumber(n_j) ? (uint16_t)n_j->valuedouble : 0;

            word_mem_entry_t *e = mem_get_or_create_locked(entry->string);
            if (e == NULL) {
                continue;
            }
            /* Merge rule: newer reviewed_at wins; on tie, higher review_count wins. */
            if (e->review_count > 0 &&
                (in_at < e->reviewed_at || (in_at == e->reviewed_at && in_n <= e->review_count))) {
                continue;
            }

            const cJSON *lv_j = cJSON_GetObjectItemCaseSensitive(entry, "lv");
            if (lv_j == NULL) {
                lv_j = cJSON_GetObjectItemCaseSensitive(entry, "level");
            }
            if (cJSON_IsNumber(lv_j)) {
                e->level = (uint8_t)lv_j->valuedouble;
            }
            e->review_count = in_n;
            const cJSON *last_j = cJSON_GetObjectItemCaseSensitive(entry, "last");
            if (cJSON_IsNumber(last_j)) {
                e->last_result = (uint8_t)last_j->valuedouble;
            }
            const cJSON *d_j = cJSON_GetObjectItemCaseSensitive(entry, "d");
            if (cJSON_IsNumber(d_j) && d_j->valuedouble >= WORD_SSP_D_MIN &&
                d_j->valuedouble <= WORD_SSP_D_MAX) {
                e->difficulty = (uint8_t)d_j->valuedouble;
            }
            const cJSON *h_j = cJSON_GetObjectItemCaseSensitive(entry, "h");
            if (cJSON_IsNumber(h_j) && h_j->valuedouble > 0.0) {
                e->halflife = (float)h_j->valuedouble;
            }
            const cJSON *next_j = cJSON_GetObjectItemCaseSensitive(entry, "next");
            if (cJSON_IsNumber(next_j)) {
                e->next_review_ts = (int64_t)next_j->valuedouble;
            }
            e->reviewed_at = in_at;
            merged++;
        }
    }
    xSemaphoreGive(s_lock);
    cJSON_Delete(root);

    if (imported_count != NULL) {
        *imported_count = merged;
    }
    return ESP_OK;
}

static void load_memory_once(void)
{
    if (s_mem_loaded || !storage_available()) {
        return;
    }

    char *json = NULL;
    size_t len = 0;
    if (storage_read_text(WORD_MEMORY_FILE, &json, &len) == ESP_OK && json != NULL) {
        size_t cnt = 0;
        if (word_memory_import_json(json, &cnt) == ESP_OK) {
            SYS_LOGI(TAG, "loaded cross-book memory (%u words)", (unsigned)cnt);
        }
        free(json);
        s_mem_loaded = true;
        return;
    }

    /* Auto-migrate legacy words/progress.json (keyed by "<book>#w<id>") if present. */
    if (storage_read_text(WORD_LEGACY_PROG_FILE, &json, &len) == ESP_OK && json != NULL) {
        cJSON *root = sys_json_parse(json, 16);
        free(json);
        if (root != NULL) {
            size_t migrated = 0;
            const cJSON *items = cJSON_GetObjectItemCaseSensitive(root, "items");
            if (cJSON_IsObject(items)) {
                xSemaphoreTake(s_lock, portMAX_DELAY);
                for (size_t i = 0; i < s_count; i++) {
                    char key[64];
                    snprintf(key, sizeof(key), "%s#w%lu", s_book, (unsigned long)s_index[i].id);
                    const cJSON *entry = cJSON_GetObjectItemCaseSensitive(items, key);
                    if (!cJSON_IsObject(entry)) {
                        continue;
                    }
                    word_mem_entry_t *e = mem_get_or_create_locked(s_index[i].spelling);
                    if (e == NULL) {
                        continue;
                    }
                    const cJSON *f;
                    if ((f = cJSON_GetObjectItemCaseSensitive(entry, "level")) && cJSON_IsNumber(f))
                        e->level = (uint8_t)f->valuedouble;
                    if ((f = cJSON_GetObjectItemCaseSensitive(entry, "n")) && cJSON_IsNumber(f))
                        e->review_count = (uint16_t)f->valuedouble;
                    if ((f = cJSON_GetObjectItemCaseSensitive(entry, "last")) && cJSON_IsNumber(f))
                        e->last_result = (uint8_t)f->valuedouble;
                    if ((f = cJSON_GetObjectItemCaseSensitive(entry, "next")) && cJSON_IsNumber(f))
                        e->next_review_ts = (int64_t)f->valuedouble;
                    if ((f = cJSON_GetObjectItemCaseSensitive(entry, "at")) && cJSON_IsNumber(f))
                        e->reviewed_at = (int64_t)f->valuedouble;
                    if ((f = cJSON_GetObjectItemCaseSensitive(entry, "d")) && cJSON_IsNumber(f))
                        e->difficulty = (uint8_t)f->valuedouble;
                    if ((f = cJSON_GetObjectItemCaseSensitive(entry, "h")) && cJSON_IsNumber(f))
                        e->halflife = (float)f->valuedouble;
                    migrated++;
                }
                xSemaphoreGive(s_lock);
            }
            cJSON_Delete(root);
            s_mem_loaded = true;
            if (migrated > 0) {
                SYS_LOGI(TAG, "migrated %u words from legacy progress.json -> memory.json",
                         (unsigned)migrated);
                (void)word_save_progress_async();
            }
            return;
        }
    }
    s_mem_loaded = true;
}

/* ------------------------------------------------------------------------ */
/* Deferred save worker + study history log                                  */
/* ------------------------------------------------------------------------ */

static void flush_history_pending(void)
{
    if (!storage_available() || s_hist_pending == NULL) {
        return;
    }
    word_review_log_entry_t local[WORD_HIST_PENDING_MAX];
    size_t n = 0;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    n = s_hist_pending_count;
    if (n > WORD_HIST_PENDING_MAX) {
        n = WORD_HIST_PENDING_MAX;
    }
    if (n > 0) {
        memcpy(local, s_hist_pending, n * sizeof(word_review_log_entry_t));
        s_hist_pending_count = 0;
    }
    xSemaphoreGive(s_lock);

    if (n == 0) {
        return;
    }

    sb_t sb;
    sb_init(&sb, n * 96);
    if (sb.oom) {
        return;
    }
    for (size_t i = 0; i < n; i++) {
        char head[32];
        snprintf(head, sizeof(head), "{\"id\":%lu,\"spelling\":", (unsigned long)local[i].id);
        sb_append(&sb, head);
        sb_append_json_str(&sb, local[i].spelling);
        char tail[80];
        snprintf(tail, sizeof(tail), ",\"result\":\"%s\",\"at\":%lld}\n",
                 word_review_name((word_review_result_t)local[i].result),
                 (long long)local[i].at);
        sb_append(&sb, tail);
    }
    if (!sb.oom) {
        (void)storage_append_file(WORD_HISTORY_FILE, sb.buf, sb.len);
    }
    heap_caps_free(sb.buf);
}

static void word_save_worker(void *arg)
{
    (void)arg;
    for (;;) {
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(10000)) == 0) {
            xSemaphoreTake(s_save_lock, portMAX_DELAY);
            if (ulTaskNotifyTake(pdTRUE, 0) == 0) {
                s_save_task = NULL;
                xSemaphoreGive(s_save_lock);
                vTaskDelete(NULL);
            }
            xSemaphoreGive(s_save_lock);
        }
        vTaskDelay(pdMS_TO_TICKS(WORD_SAVE_DEBOUNCE_MS));
        flush_history_pending();
        esp_err_t err = word_save_progress();
        if (err == ESP_ERR_NOT_FINISHED) {
            for (int i = 0; i < 10 && err == ESP_ERR_NOT_FINISHED; i++) {
                vTaskDelay(pdMS_TO_TICKS(200));
                err = word_save_progress();
            }
        }
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            SYS_LOGW(TAG, "deferred memory save failed: %s", esp_err_to_name(err));
        }
    }
}

esp_err_t word_save_progress(void)
{
    if (!s_initialized || !storage_available()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!book_settled()) {
        return ESP_ERR_NOT_FINISHED;
    }
    char *json = NULL;
    size_t len = 0;
    esp_err_t err = word_memory_export_json(&json, &len);
    if (err != ESP_OK) {
        return err;
    }
    err = storage_write_file(WORD_MEMORY_FILE, json, len);
    heap_caps_free(json);
    if (err == ESP_OK) {
        (void)sys_event_post_to(WORD_EVENT, WORD_EVENT_PROGRESS_SAVED, NULL, 0);
    }
    return err;
}

esp_err_t word_save_progress_async(void)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_save_lock == NULL) {
        s_save_lock = xSemaphoreCreateMutexStatic(&s_save_lock_buf);
    }
    xSemaphoreTake(s_save_lock, portMAX_DELAY);
    if (s_save_task == NULL) {
        if (xTaskCreate(word_save_worker, "th_word_save", WORD_SAVE_TASK_STACK,
                        NULL, WORD_SAVE_TASK_PRIO, &s_save_task) != pdPASS) {
            s_save_task = NULL;
            xSemaphoreGive(s_save_lock);
            flush_history_pending();
            return word_save_progress();
        }
    }
    TaskHandle_t task = s_save_task;
    xSemaphoreGive(s_save_lock);
    xTaskNotifyGive(task);
    return ESP_OK;
}

esp_err_t word_history_append(uint32_t id, const char *spelling,
                              word_review_result_t result)
{
    if (!s_initialized || spelling == NULL || s_hist_pending == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_hist_pending_count < WORD_HIST_PENDING_MAX) {
        word_review_log_entry_t *e = &s_hist_pending[s_hist_pending_count++];
        e->id = id;
        strlcpy(e->spelling, spelling, sizeof(e->spelling));
        e->result = (uint8_t)result;
        e->at = now_stamp();
    }
    xSemaphoreGive(s_lock);
    return word_save_progress_async();
}

esp_err_t word_history_read(word_review_log_entry_t *out, size_t max,
                            size_t *count, bool today_only)
{
    if (count != NULL) {
        *count = 0;
    }
    if (out == NULL || max == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!storage_available()) {
        return ESP_OK;
    }
    flush_history_pending();

    char abspath[192];
    if (storage_abspath(WORD_HISTORY_FILE, abspath, sizeof(abspath)) != ESP_OK) {
        return ESP_OK;
    }
    FILE *fp = fopen(abspath, "r");
    if (fp == NULL) {
        return ESP_OK;
    }

    const int64_t day0 = today_only ? day_start_stamp() : 0;
    word_review_log_entry_t *ring = (word_review_log_entry_t *)psram_calloc(
        max, sizeof(word_review_log_entry_t));
    char *line = (char *)psram_malloc(512);
    if (ring == NULL || line == NULL) {
        fclose(fp);
        heap_caps_free(ring);
        heap_caps_free(line);
        return ESP_ERR_NO_MEM;
    }

    size_t total = 0;
    while (fgets(line, 512, fp) != NULL) {
        cJSON *obj = sys_json_parse(line, 8);
        if (obj == NULL) {
            continue;
        }
        const cJSON *at_j = cJSON_GetObjectItemCaseSensitive(obj, "at");
        const int64_t at = cJSON_IsNumber(at_j) ? (int64_t)at_j->valuedouble : 0;
        if (today_only && day0 > 0 && at < day0) {
            cJSON_Delete(obj);
            continue;
        }
        word_review_log_entry_t *slot = &ring[total % max];
        memset(slot, 0, sizeof(*slot));
        const cJSON *id_j = cJSON_GetObjectItemCaseSensitive(obj, "id");
        slot->id = cJSON_IsNumber(id_j) ? (uint32_t)id_j->valuedouble : 0;
        const cJSON *sp_j = cJSON_GetObjectItemCaseSensitive(obj, "spelling");
        if (cJSON_IsString(sp_j)) {
            strlcpy(slot->spelling, sp_j->valuestring, sizeof(slot->spelling));
        }
        const cJSON *res_j = cJSON_GetObjectItemCaseSensitive(obj, "result");
        word_review_result_t r = WORD_REVIEW_UNKNOWN;
        if (cJSON_IsString(res_j)) {
            (void)word_review_from_name(res_j->valuestring, &r);
        }
        slot->result = (uint8_t)r;
        slot->at = at;
        total++;
        cJSON_Delete(obj);
    }
    fclose(fp);
    heap_caps_free(line);

    const size_t keep = (total < max) ? total : max;
    const size_t start = (total < max) ? 0 : (total % max);
    for (size_t i = 0; i < keep; i++) {
        out[i] = ring[(start + i) % max];
    }
    heap_caps_free(ring);
    if (count != NULL) {
        *count = keep;
    }
    return ESP_OK;
}

esp_err_t word_history_clear(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_hist_pending_count = 0;
    xSemaphoreGive(s_lock);
    if (storage_available()) {
        (void)storage_delete_file(WORD_HISTORY_FILE);
    }
    return ESP_OK;
}

/* ------------------------------------------------------------------------ */
/* Queue builder (due sorted by urgency + daily_new new words)               */
/* ------------------------------------------------------------------------ */

typedef struct {
    uint32_t idx;
    int64_t  due_ts;
} due_pair_t;

static int cmp_due_pair(const void *a, const void *b)
{
    const due_pair_t *da = (const due_pair_t *)a;
    const due_pair_t *db = (const due_pair_t *)b;
    if (da->due_ts < db->due_ts) return -1;
    if (da->due_ts > db->due_ts) return 1;
    return (da->idx < db->idx) ? -1 : 1;
}

static void build_queue_locked(void)
{
    if (s_queue == NULL) {
        s_queue = (word_queue_slot_t *)psram_calloc(WORD_QUEUE_CAP, sizeof(word_queue_slot_t));
        if (s_queue == NULL) {
            return;
        }
    }
    s_queue_len = 0;
    s_queue_pos = 0;
    s_have_last_served = false;

    if (s_count == 0 || s_index == NULL) {
        return;
    }

    const int64_t now = now_stamp();
    const size_t rev_cap = (s_daily_review_max < WORD_QUEUE_CAP) ? s_daily_review_max : WORD_QUEUE_CAP;
    due_pair_t *due = (due_pair_t *)psram_malloc((s_count < 1024 ? s_count : 1024) * sizeof(due_pair_t));
    size_t due_n = 0;
    const size_t due_buf_cap = (s_count < 1024 ? s_count : 1024);

    /* Pass 1: collect due review words. */
    for (size_t i = 0; i < s_count; i++) {
        word_mem_entry_t *m = mem_find_locked(s_index[i].spelling, s_index[i].hash);
        if (m != NULL && m->review_count > 0 && m->next_review_ts <= now) {
            if (due != NULL && due_n < due_buf_cap) {
                due[due_n].idx = (uint32_t)i;
                due[due_n].due_ts = m->next_review_ts;
                due_n++;
            } else if (s_queue_len < rev_cap) {
                s_queue[s_queue_len++] = (word_queue_slot_t){ .idx = (uint32_t)i };
            }
        }
    }
    if (due != NULL) {
        if (due_n > 1) {
            qsort(due, due_n, sizeof(due_pair_t), cmp_due_pair);
        }
        for (size_t i = 0; i < due_n && s_queue_len < rev_cap; i++) {
            s_queue[s_queue_len++] = (word_queue_slot_t){ .idx = due[i].idx };
        }
        heap_caps_free(due);
    }

    /* Pass 2: append new words up to s_daily_new. */
    size_t added_new = 0;
    for (size_t i = 0; i < s_count && added_new < s_daily_new && s_queue_len < WORD_QUEUE_CAP; i++) {
        word_mem_entry_t *m = mem_find_locked(s_index[i].spelling, s_index[i].hash);
        if (m == NULL || m->review_count == 0) {
            s_queue[s_queue_len++] = (word_queue_slot_t){ .idx = (uint32_t)i };
            added_new++;
        }
    }

    /* Fallback: if nothing due and no new words remain, offer earliest upcoming words. */
    if (s_queue_len == 0) {
        size_t take = (s_count < s_daily_new) ? s_count : s_daily_new;
        if (take > WORD_QUEUE_CAP) {
            take = WORD_QUEUE_CAP;
        }
        for (size_t i = 0; i < take; i++) {
            s_queue[s_queue_len++] = (word_queue_slot_t){ .idx = (uint32_t)i };
        }
    }
}

/* ------------------------------------------------------------------------ */
/* Book loading (.jsonl offset indexer + legacy .json fallback)              */
/* ------------------------------------------------------------------------ */

static void free_book_buffers_locked(void)
{
    heap_caps_free(s_index);
    heap_caps_free(s_legacy_items);
    s_index = NULL;
    s_legacy_items = NULL;
    s_count = 0;
    s_queue_len = 0;
    s_queue_pos = 0;
    s_have_last_served = false;
    s_book_gen++;
    cache_clear_locked();
}

static esp_err_t index_jsonl_file(const char *relpath, const char *fallback_title)
{
    char abspath[192];
    if (storage_abspath(relpath, abspath, sizeof(abspath)) != ESP_OK) {
        return ESP_ERR_INVALID_STATE;
    }
    FILE *fp = fopen(abspath, "r");
    if (fp == NULL) {
        return ESP_ERR_NOT_FOUND;
    }

    char *line = (char *)psram_malloc(WORD_LINE_BUF_SIZE);
    size_t cap = 256;
    word_index_t *arr = (word_index_t *)psram_malloc(cap * sizeof(word_index_t));
    if (line == NULL || arr == NULL) {
        fclose(fp);
        heap_caps_free(line);
        heap_caps_free(arr);
        return ESP_ERR_NO_MEM;
    }

    char title[WORD_BOOK_TITLE_MAX];
    strlcpy(title, fallback_title, sizeof(title));

    size_t count = 0;
    for (;;) {
        const long pos = ftell(fp);
        if (fgets(line, WORD_LINE_BUF_SIZE, fp) == NULL) {
            break;
        }
        const size_t llen = strlen(line);
        if (llen < 4) {
            continue;
        }
        cJSON *obj = sys_json_parse(line, 12);
        if (obj == NULL) {
            continue;
        }
        if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(obj, "_meta"))) {
            const cJSON *t = cJSON_GetObjectItemCaseSensitive(obj, "title");
            if (cJSON_IsString(t) && t->valuestring[0] != '\0') {
                strlcpy(title, t->valuestring, sizeof(title));
            }
            cJSON_Delete(obj);
            continue;
        }

        const cJSON *sp = cJSON_GetObjectItemCaseSensitive(obj, "spelling");
        if (!cJSON_IsString(sp) || sp->valuestring[0] == '\0') {
            cJSON_Delete(obj);
            continue;
        }
        if (count >= WORD_MAX_ITEMS) {
            cJSON_Delete(obj);
            break;
        }
        if (count >= cap) {
            size_t ncap = cap * 2;
            if (ncap > WORD_MAX_ITEMS) {
                ncap = WORD_MAX_ITEMS;
            }
            word_index_t *narr = (word_index_t *)psram_malloc(ncap * sizeof(word_index_t));
            if (narr == NULL) {
                cJSON_Delete(obj);
                break;
            }
            memcpy(narr, arr, count * sizeof(word_index_t));
            heap_caps_free(arr);
            arr = narr;
            cap = ncap;
        }

        const cJSON *id_j = cJSON_GetObjectItemCaseSensitive(obj, "id");
        word_index_t *w = &arr[count];
        w->id = (cJSON_IsNumber(id_j) && id_j->valuedouble > 0)
                    ? (uint32_t)id_j->valuedouble
                    : (uint32_t)(count + 1);
        w->offset = (uint32_t)pos;
        w->line_len = (uint16_t)(llen < 65535 ? llen : 65535);
        char full_lower[WORD_SPELLING_MAX];
        w->hash = fnv1a_lower(sp->valuestring, full_lower, sizeof(full_lower));
        strlcpy(w->spelling, full_lower, sizeof(w->spelling));
        count++;
        cJSON_Delete(obj);
    }

    fclose(fp);
    heap_caps_free(line);

    /* Notebook is allowed to be empty (0 words); regular books require >= 1 word. */
    if (count == 0 && strcmp(s_book, WORD_NOTEBOOK_NAME) != 0) {
        heap_caps_free(arr);
        return ESP_ERR_NOT_FOUND;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    free_book_buffers_locked();
    s_index = arr;
    s_count = count;
    s_book_is_jsonl = true;
    strlcpy(s_book_relpath, relpath, sizeof(s_book_relpath));
    strlcpy(s_book_title, title, sizeof(s_book_title));
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

static esp_err_t parse_legacy_json_file(const char *relpath, const char *fallback_title)
{
    char *json = NULL;
    size_t len = 0;
    esp_err_t err = storage_read_text(relpath, &json, &len);
    if (err != ESP_OK || json == NULL) {
        return err;
    }
    cJSON *root = sys_json_parse(json, 24);
    free(json);
    if (root == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    char title[WORD_BOOK_TITLE_MAX];
    strlcpy(title, fallback_title, sizeof(title));
    const cJSON *name_j = cJSON_GetObjectItemCaseSensitive(root, "name");
    if (cJSON_IsString(name_j) && name_j->valuestring[0] != '\0') {
        strlcpy(title, name_j->valuestring, sizeof(title));
    }

    const cJSON *words = cJSON_GetObjectItemCaseSensitive(root, "words");
    if (!cJSON_IsArray(words)) {
        cJSON_Delete(root);
        return ESP_ERR_INVALID_ARG;
    }

    size_t raw_n = (size_t)cJSON_GetArraySize(words);
    if (raw_n > WORD_LEGACY_MAX) {
        SYS_LOGW(TAG, "legacy JSON book truncated from %u to %d (convert to .jsonl for 12000+)",
                 (unsigned)raw_n, WORD_LEGACY_MAX);
        raw_n = WORD_LEGACY_MAX;
    }
    if (raw_n == 0) {
        cJSON_Delete(root);
        return ESP_ERR_NOT_FOUND;
    }

    word_index_t *idx = (word_index_t *)psram_calloc(raw_n, sizeof(word_index_t));
    word_item_t *items = (word_item_t *)psram_calloc(raw_n, sizeof(word_item_t));
    if (idx == NULL || items == NULL) {
        cJSON_Delete(root);
        heap_caps_free(idx);
        heap_caps_free(items);
        return ESP_ERR_NO_MEM;
    }

    size_t count = 0;
    const cJSON *el = NULL;
    cJSON_ArrayForEach(el, words) {
        if (count >= raw_n || !cJSON_IsObject(el)) {
            continue;
        }
        word_item_t *it = &items[count];
        parse_item_fields(el, (uint32_t)(count + 1), it);
        if (it->spelling[0] == '\0') {
            continue;
        }
        idx[count].id = it->id;
        idx[count].offset = WORD_OFFSET_LEGACY;
        idx[count].line_len = 0;
        char lower[WORD_SPELLING_MAX];
        idx[count].hash = fnv1a_lower(it->spelling, lower, sizeof(lower));
        strlcpy(idx[count].spelling, lower, sizeof(idx[count].spelling));
        count++;
    }
    cJSON_Delete(root);

    if (count == 0) {
        heap_caps_free(idx);
        heap_caps_free(items);
        return ESP_ERR_NOT_FOUND;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    free_book_buffers_locked();
    s_index = idx;
    s_legacy_items = items;
    s_count = count;
    s_book_is_jsonl = false;
    strlcpy(s_book_relpath, relpath, sizeof(s_book_relpath));
    strlcpy(s_book_title, title, sizeof(s_book_title));
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

esp_err_t word_reload(void)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    book_set_state(WORD_BOOK_LOADING, ESP_OK);
    (void)sys_event_post_to(WORD_EVENT, WORD_EVENT_BOOK_LOADING, NULL, 0);

    if (storage_available()) {
        (void)storage_mkdir_p(WORD_DIR);
        (void)ensure_notebook_exists();
        nb_refresh_index();
    }

    char rel_jsonl[96];
    char rel_json[96];
    snprintf(rel_jsonl, sizeof(rel_jsonl), "%s/%s.jsonl", WORD_DIR, s_book);
    snprintf(rel_json, sizeof(rel_json), "%s/%s.json", WORD_DIR, s_book);

    esp_err_t err = ESP_ERR_NOT_FOUND;
    if (storage_available()) {
        err = index_jsonl_file(rel_jsonl, s_book);
        if (err != ESP_OK) {
            err = parse_legacy_json_file(rel_json, s_book);
        }
    }

    /* If active book is missing and it's the default book, seed the built-in .jsonl! */
    if (err != ESP_OK && storage_available() && strcmp(s_book, WORD_DEFAULT_BOOK) == 0) {
        if (storage_write_file(rel_jsonl, WORD_DEFAULT_BOOK_JSONL,
                               strlen(WORD_DEFAULT_BOOK_JSONL)) == ESP_OK) {
            err = index_jsonl_file(rel_jsonl, s_book);
        }
    }

    if (err != ESP_OK && strcmp(s_book, WORD_DEFAULT_BOOK) != 0) {
        SYS_LOGW(TAG, "book '%s' failed (%s); falling back to '%s'",
                 s_book, esp_err_to_name(err), WORD_DEFAULT_BOOK);
        strlcpy(s_book, WORD_DEFAULT_BOOK, sizeof(s_book));
        snprintf(rel_jsonl, sizeof(rel_jsonl), "%s/%s.jsonl", WORD_DIR, s_book);
        if (storage_available()) {
            err = index_jsonl_file(rel_jsonl, s_book);
            if (err != ESP_OK && storage_write_file(rel_jsonl, WORD_DEFAULT_BOOK_JSONL,
                                                    strlen(WORD_DEFAULT_BOOK_JSONL)) == ESP_OK) {
                err = index_jsonl_file(rel_jsonl, s_book);
            }
        }
    }

    if (err != ESP_OK) {
        book_set_state(WORD_BOOK_FAILED, err);
        (void)sys_event_post_to(WORD_EVENT, WORD_EVENT_LOAD_FAILED, &err, sizeof(err));
        SYS_LOGE(TAG, "failed to load wordbook '%s': %s", s_book, esp_err_to_name(err));
        return err;
    }

    load_memory_once();

    xSemaphoreTake(s_lock, portMAX_DELAY);
    build_queue_locked();
    const size_t total = s_count;
    xSemaphoreGive(s_lock);

    book_set_state(WORD_BOOK_READY, ESP_OK);
    (void)sys_event_post_to(WORD_EVENT, WORD_EVENT_LOADED, &total, sizeof(total));
    (void)sys_notify("word_updated", "{\"reason\":\"loaded\"}");
    SYS_LOGI(TAG, "wordbook '%s' (%s) ready: %u words, %u in today's queue, mem=%u",
             s_book, s_book_title, (unsigned)total, (unsigned)s_queue_len,
             (unsigned)s_mem_count);
    return ESP_OK;
}

static void word_loader_task(void *arg)
{
    (void)arg;
    for (;;) {
        s_loader_again = false;
        (void)word_reload();
        if (!s_loader_again) {
            break;
        }
    }
    s_loader_running = false;
    vTaskDelete(NULL);
}

esp_err_t word_reload_async(void)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_loader_running) {
        s_loader_again = true;
        return ESP_OK;
    }
    s_loader_running = true;
    if (xTaskCreate(word_loader_task, "th_word_load", WORD_BOOK_TASK_STACK,
                    NULL, WORD_BOOK_TASK_PRIO, NULL) != pdPASS) {
        s_loader_running = false;
        return word_reload();
    }
    return ESP_OK;
}

/* ------------------------------------------------------------------------ */
/* Public lifecycle & book management API                                    */
/* ------------------------------------------------------------------------ */

esp_err_t word_service_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }
    s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    if (s_lock == NULL) {
        return ESP_ERR_NO_MEM;
    }
    s_nb_lock = xSemaphoreCreateMutexStatic(&s_nb_lock_buf);
    if (s_nb_lock == NULL) {
        return ESP_ERR_NO_MEM;
    }

    s_card_cache = (word_cache_slot_t *)psram_calloc(WORD_CARD_CACHE_SLOTS,
                                                     sizeof(word_cache_slot_t));
    s_hist_pending = (word_review_log_entry_t *)psram_calloc(
        WORD_HIST_PENDING_MAX, sizeof(word_review_log_entry_t));

    char saved_book[WORD_BOOK_NAME_MAX] = { 0 };
    if (sys_config_get_str(SYS_KEY_WORD_BOOK, saved_book, sizeof(saved_book)) == ESP_OK &&
        word_book_name_valid(saved_book)) {
        strlcpy(s_book, saved_book, sizeof(s_book));
    }

    int32_t daily = 0;
    if (sys_config_get_i32(SYS_KEY_WORD_DAILY, &daily) == ESP_OK && daily >= 1 && daily <= 200) {
        s_daily_new = (uint32_t)daily;
    }
    int32_t rev_max = 0;
    if (sys_config_get_i32(SYS_KEY_WORD_REV_MAX, &rev_max) == ESP_OK &&
        rev_max >= 5 && rev_max <= 300) {
        s_daily_review_max = (uint32_t)rev_max;
    }

    s_initialized = true;
    (void)word_service_register_http();
    return word_reload_async();
}

word_book_state_t word_book_state(void)
{
    return __atomic_load_n(&s_book_state, __ATOMIC_ACQUIRE);
}

esp_err_t word_book_error(void)
{
    return __atomic_load_n(&s_book_error, __ATOMIC_ACQUIRE);
}

const char *word_get_book(void)
{
    return s_book;
}

const char *word_get_book_title(void)
{
    return s_book_title[0] ? s_book_title : s_book;
}

size_t word_count(void)
{
    if (book_guard() != ESP_OK) {
        return 0;
    }
    return s_count;
}

esp_err_t word_set_book(const char *book)
{
    if (!s_initialized || !word_book_name_valid(book)) {
        return ESP_ERR_INVALID_ARG;
    }
    strlcpy(s_book, book, sizeof(s_book));
    (void)sys_config_set_str(SYS_KEY_WORD_BOOK, s_book);
    return word_reload_async();
}

static void inspect_book_file(const char *abspath, bool is_jsonl, word_book_info_t *info)
{
    strlcpy(info->title, info->name, sizeof(info->title));
    info->word_count = 0;

    if (strcmp(info->name, s_book) == 0 && book_guard() == ESP_OK) {
        strlcpy(info->title, s_book_title, sizeof(info->title));
        info->word_count = s_count;
        return;
    }

    FILE *fp = fopen(abspath, "r");
    if (fp == NULL) {
        return;
    }
    char *buf = (char *)psram_malloc(WORD_LINE_BUF_SIZE);
    if (buf == NULL) {
        fclose(fp);
        return;
    }

    if (is_jsonl) {
        bool first_checked = false;
        while (fgets(buf, WORD_LINE_BUF_SIZE, fp) != NULL) {
            if (strlen(buf) < 4) {
                continue;
            }
            if (!first_checked) {
                first_checked = true;
                if (strstr(buf, "\"_meta\"") != NULL) {
                    cJSON *obj = sys_json_parse(buf, 8);
                    if (obj != NULL) {
                        const cJSON *t = cJSON_GetObjectItemCaseSensitive(obj, "title");
                        if (cJSON_IsString(t) && t->valuestring[0] != '\0') {
                            strlcpy(info->title, t->valuestring, sizeof(info->title));
                        }
                        cJSON_Delete(obj);
                    }
                    continue;
                }
            }
            info->word_count++;
        }
    } else {
        /* Quick scan for legacy .json: extract "name" & count "\"spelling\"" occurrences. */
        size_t nread = 0;
        bool got_name = false;
        while ((nread = fread(buf, 1, WORD_LINE_BUF_SIZE - 1, fp)) > 0) {
            buf[nread] = '\0';
            if (!got_name) {
                const char *np = strstr(buf, "\"name\"");
                if (np != NULL) {
                    const char *q1 = strchr(np + 6, '"');
                    const char *q2 = q1 ? strchr(q1 + 1, '"') : NULL;
                    if (q1 && q2 && q2 > q1 + 1) {
                        size_t tl = (size_t)(q2 - q1 - 1);
                        if (tl >= sizeof(info->title)) {
                            tl = sizeof(info->title) - 1;
                        }
                        memcpy(info->title, q1 + 1, tl);
                        info->title[tl] = '\0';
                        got_name = true;
                    }
                }
            }
            const char *p = buf;
            while ((p = strstr(p, "\"spelling\"")) != NULL) {
                info->word_count++;
                p += 10;
            }
        }
    }
    heap_caps_free(buf);
    fclose(fp);
}

esp_err_t word_list_books(word_book_info_t *out, size_t max, size_t *count)
{
    if (count != NULL) {
        *count = 0;
    }
    if (out == NULL || max == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!storage_available()) {
        return ESP_ERR_INVALID_STATE;
    }

    char dir_path[192];
    if (storage_abspath(WORD_DIR, dir_path, sizeof(dir_path)) != ESP_OK) {
        return ESP_FAIL;
    }
    DIR *dir = opendir(dir_path);
    if (dir == NULL) {
        return ESP_OK;
    }

    size_t n = 0;
    struct dirent *de = NULL;
    while ((de = readdir(dir)) != NULL && n < max) {
        const char *fn = de->d_name;
        const size_t fn_len = strlen(fn);
        bool is_jsonl = false;
        size_t stem_len = 0;
        if (fn_len > 6 && strcmp(fn + fn_len - 6, ".jsonl") == 0) {
            is_jsonl = true;
            stem_len = fn_len - 6;
        } else if (fn_len > 5 && strcmp(fn + fn_len - 5, ".json") == 0) {
            is_jsonl = false;
            stem_len = fn_len - 5;
        } else {
            continue;
        }
        if (stem_len == 0 || stem_len >= WORD_BOOK_NAME_MAX) {
            continue;
        }
        char slug[WORD_BOOK_NAME_MAX];
        memcpy(slug, fn, stem_len);
        slug[stem_len] = '\0';
        if (!word_book_name_valid(slug)) {
            continue;
        }

        /* Deduplicate if both .jsonl and .json exist: prefer .jsonl. */
        int dup = -1;
        for (size_t i = 0; i < n; i++) {
            if (strcmp(out[i].name, slug) == 0) {
                dup = (int)i;
                break;
            }
        }
        if (dup >= 0 && (!is_jsonl || out[dup].is_jsonl)) {
            continue;
        }

        char full[256];
        snprintf(full, sizeof(full), "%s/%s.%s", dir_path, slug, is_jsonl ? "jsonl" : "json");
        struct stat st;
        if (stat(full, &st) != 0) {
            continue;
        }

        word_book_info_t *slot = (dup >= 0) ? &out[dup] : &out[n++];
        memset(slot, 0, sizeof(*slot));
        strlcpy(slot->name, slug, sizeof(slot->name));
        slot->file_size = (size_t)st.st_size;
        slot->is_jsonl = is_jsonl;
        slot->is_active = (strcmp(slug, s_book) == 0);
        slot->is_notebook = (strcmp(slug, WORD_NOTEBOOK_NAME) == 0);
        slot->is_builtin = (strcmp(slug, WORD_DEFAULT_BOOK) == 0);
        inspect_book_file(full, is_jsonl, slot);
    }
    closedir(dir);

    if (count != NULL) {
        *count = n;
    }
    return ESP_OK;
}

esp_err_t word_delete_book(const char *book)
{
    if (!word_book_name_valid(book)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (strcmp(book, WORD_NOTEBOOK_NAME) == 0 || strcmp(book, WORD_DEFAULT_BOOK) == 0) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!storage_available()) {
        return ESP_ERR_INVALID_STATE;
    }

    char rel1[96], rel2[96];
    snprintf(rel1, sizeof(rel1), "%s/%s.jsonl", WORD_DIR, book);
    snprintf(rel2, sizeof(rel2), "%s/%s.json", WORD_DIR, book);

    esp_err_t e1 = storage_delete_file(rel1);
    esp_err_t e2 = storage_delete_file(rel2);
    if (e1 != ESP_OK && e2 != ESP_OK) {
        return ESP_ERR_NOT_FOUND;
    }

    (void)sys_event_post_to(WORD_EVENT, WORD_EVENT_BOOKS_CHANGED, NULL, 0);
    (void)sys_notify("word_updated", "{\"reason\":\"books\"}");
    if (strcmp(s_book, book) == 0) {
        (void)word_set_book(WORD_DEFAULT_BOOK);
    }
    return ESP_OK;
}

static bool str_icontains(const char *hay, const char *needle)
{
    if (needle == NULL || needle[0] == '\0') {
        return true;
    }
    if (hay == NULL || hay[0] == '\0') {
        return false;
    }
    const size_t nlen = strlen(needle);
    for (const char *p = hay; *p != '\0'; p++) {
        size_t i = 0;
        while (i < nlen && p[i] != '\0' &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) {
            return true;
        }
    }
    return false;
}

esp_err_t word_browse_book(const char *book, size_t offset, size_t limit,
                           const char *query, word_item_t *out, size_t *count,
                           size_t *total_matched)
{
    if (count != NULL) *count = 0;
    if (total_matched != NULL) *total_matched = 0;
    if (!word_book_name_valid(book) || out == NULL || limit == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!storage_available()) {
        return ESP_ERR_INVALID_STATE;
    }

    /* Fast path: browsing active book without query uses offset index directly! */
    if (strcmp(book, s_book) == 0 && book_guard() == ESP_OK &&
        (query == NULL || query[0] == '\0')) {
        const size_t total = s_count;
        if (total_matched != NULL) {
            *total_matched = total;
        }
        size_t written = 0;
        for (size_t i = offset; i < total && written < limit; i++) {
            if (hydrate_index(i, &out[written]) == ESP_OK) {
                written++;
            }
        }
        if (count != NULL) {
            *count = written;
        }
        return ESP_OK;
    }

    /* General streaming scan for any .jsonl book (or substring search). */
    char rel[96], abspath[192];
    snprintf(rel, sizeof(rel), "%s/%s.jsonl", WORD_DIR, book);
    if (storage_abspath(rel, abspath, sizeof(abspath)) != ESP_OK) {
        return ESP_FAIL;
    }
    FILE *fp = fopen(abspath, "r");
    if (fp == NULL) {
        /* Fallback: if active legacy .json book, scan in-memory items. */
        if (strcmp(book, s_book) == 0 && s_legacy_items != NULL) {
            word_item_t *it = (word_item_t *)psram_malloc(sizeof(word_item_t));
            if (it == NULL) return ESP_ERR_NO_MEM;
            size_t matched = 0, written = 0;
            for (size_t i = 0; i < s_count; i++) {
                if (hydrate_index(i, it) != ESP_OK) continue;
                if (str_icontains(it->spelling, query) || str_icontains(it->meaning, query)) {
                    if (matched >= offset && written < limit) {
                        out[written++] = *it;
                    }
                    matched++;
                }
            }
            heap_caps_free(it);
            if (count != NULL) *count = written;
            if (total_matched != NULL) *total_matched = matched;
            return ESP_OK;
        }
        return ESP_ERR_NOT_FOUND;
    }

    char *line = (char *)psram_malloc(WORD_LINE_BUF_SIZE);
    word_item_t *it = (word_item_t *)psram_malloc(sizeof(word_item_t));
    if (line == NULL || it == NULL) {
        fclose(fp);
        heap_caps_free(line);
        heap_caps_free(it);
        return ESP_ERR_NO_MEM;
    }

    size_t matched = 0, written = 0;
    uint32_t seq = 1;
    while (fgets(line, WORD_LINE_BUF_SIZE, fp) != NULL) {
        if (strlen(line) < 4) continue;
        cJSON *obj = sys_json_parse(line, 12);
        if (obj == NULL) continue;
        if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(obj, "_meta"))) {
            cJSON_Delete(obj);
            continue;
        }
        parse_item_fields(obj, seq++, it);
        cJSON_Delete(obj);
        if (it->spelling[0] == '\0') continue;

        if (str_icontains(it->spelling, query) || str_icontains(it->meaning, query)) {
            if (matched >= offset && written < limit) {
                xSemaphoreTake(s_lock, portMAX_DELAY);
                apply_mem_to_item_locked(it);
                it->in_notebook = nb_contains_locked(it->spelling);
                xSemaphoreGive(s_lock);
                out[written++] = *it;
            }
            matched++;
        }
    }
    fclose(fp);
    heap_caps_free(line);
    heap_caps_free(it);

    if (count != NULL) *count = written;
    if (total_matched != NULL) *total_matched = matched;
    return ESP_OK;
}

/* ------------------------------------------------------------------------ */
/* Queue access, review & session re-queue                                   */
/* ------------------------------------------------------------------------ */

esp_err_t word_get_today(word_item_t *out, size_t max, size_t *count)
{
    if (count != NULL) *count = 0;
    esp_err_t g = book_guard();
    if (g != ESP_OK) return g;

    uint32_t idxs[128];
    uint8_t rq_cnt[128];
    bool is_rq[128];
    size_t n = 0;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    n = s_queue_len;
    if (out != NULL) {
        if (n > max) n = max;
        if (n > 128) n = 128;
        for (size_t i = 0; i < n; i++) {
            idxs[i] = s_queue[i].idx;
            rq_cnt[i] = s_queue[i].requeue_count;
            is_rq[i] = s_queue[i].is_requeue;
        }
    }
    xSemaphoreGive(s_lock);

    if (out == NULL) {
        if (count != NULL) *count = n;
        return ESP_OK;
    }

    size_t written = 0;
    for (size_t i = 0; i < n; i++) {
        if (hydrate_index(idxs[i], &out[written]) == ESP_OK) {
            out[written].is_requeue = is_rq[i];
            out[written].requeue_count = rq_cnt[i];
            written++;
        }
    }
    if (count != NULL) *count = written;
    return ESP_OK;
}

esp_err_t word_next(word_item_t *out)
{
    if (out == NULL) return ESP_ERR_INVALID_ARG;
    esp_err_t g = book_guard();
    if (g != ESP_OK) return g;

    word_queue_slot_t slot;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_queue_len == 0) {
        build_queue_locked();
    }
    if (s_queue_len == 0) {
        xSemaphoreGive(s_lock);
        return ESP_ERR_NOT_FOUND;
    }
    if (s_queue_pos >= s_queue_len) {
        build_queue_locked();
        if (s_queue_len == 0) {
            xSemaphoreGive(s_lock);
            return ESP_ERR_NOT_FOUND;
        }
    }
    slot = s_queue[s_queue_pos++];
    s_last_served = slot;
    s_have_last_served = true;
    xSemaphoreGive(s_lock);

    esp_err_t err = hydrate_index(slot.idx, out);
    if (err == ESP_OK) {
        out->is_requeue = slot.is_requeue;
        out->requeue_count = slot.requeue_count;
    }
    return err;
}

esp_err_t word_get(uint32_t id, word_item_t *out)
{
    if (out == NULL) return ESP_ERR_INVALID_ARG;
    esp_err_t g = book_guard();
    if (g != ESP_OK) return g;

    size_t found = (size_t)-1;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (size_t i = 0; i < s_count; i++) {
        if (s_index[i].id == id) {
            found = i;
            break;
        }
    }
    xSemaphoreGive(s_lock);
    if (found == (size_t)-1) {
        return ESP_ERR_NOT_FOUND;
    }
    return hydrate_index(found, out);
}

esp_err_t word_find_by_spelling(const char *spelling, word_item_t *out)
{
    if (spelling == NULL || out == NULL) return ESP_ERR_INVALID_ARG;
    esp_err_t g = book_guard();
    if (g != ESP_OK) return g;

    char lower[WORD_SPELLING_MAX];
    const uint32_t h = fnv1a_lower(spelling, lower, sizeof(lower));
    char short_lower[32];
    strlcpy(short_lower, lower, sizeof(short_lower));

    size_t found = (size_t)-1;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (size_t i = 0; i < s_count; i++) {
        if (s_index[i].hash == h && strcmp(s_index[i].spelling, short_lower) == 0) {
            found = i;
            break;
        }
    }
    xSemaphoreGive(s_lock);
    if (found == (size_t)-1) {
        return ESP_ERR_NOT_FOUND;
    }
    return hydrate_index(found, out);
}

esp_err_t word_restart_queue(void)
{
    esp_err_t g = book_guard();
    if (g != ESP_OK) return g;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    build_queue_locked();
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

esp_err_t word_queue_position(size_t *position, size_t *total)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (position != NULL) *position = s_queue_pos;
    if (total != NULL) *total = s_queue_len;
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

static void apply_ssp_schedule_locked(word_mem_entry_t *m, word_review_result_t result,
                                      int64_t now)
{
    const int64_t prev_at = m->reviewed_at;
    m->last_result = (uint8_t)result;
    m->review_count++;
    m->reviewed_at = now;

    word_ssp_grade_t grade = WORD_SSP_UNKNOWN;
    switch (result) {
    case WORD_REVIEW_KNOWN:
        if (m->level < 5) m->level++;
        s_known_total++;
        grade = WORD_SSP_KNOWN;
        break;
    case WORD_REVIEW_FUZZY:
        s_fuzzy_total++;
        grade = WORD_SSP_FUZZY;
        break;
    case WORD_REVIEW_UNKNOWN:
    default:
        m->level = 0;
        s_unknown_total++;
        grade = WORD_SSP_UNKNOWN;
        break;
    }

    float elapsed_days = 0.0f;
    if (prev_at > 0 && now > prev_at) {
        elapsed_days = (float)(now - prev_at) / 86400.0f;
    }
    word_ssp_review(&m->difficulty, &m->halflife, grade, elapsed_days);
    const int32_t days = word_ssp_next_interval_days(m->difficulty, m->halflife);
    m->next_review_ts = now + (int64_t)days * 86400;
}

static void requeue_insert_locked(uint32_t idx, uint8_t next_rq_count, size_t gap)
{
    if (s_queue == NULL || s_queue_len >= WORD_QUEUE_CAP || next_rq_count > WORD_REQUEUE_MAX) {
        return;
    }
    size_t pos = s_queue_pos + gap;
    if (pos > s_queue_len) {
        pos = s_queue_len;
    }
    if (pos < s_queue_len) {
        memmove(&s_queue[pos + 1], &s_queue[pos],
                (s_queue_len - pos) * sizeof(word_queue_slot_t));
    }
    s_queue[pos] = (word_queue_slot_t){
        .idx = idx,
        .requeue_count = next_rq_count,
        .is_requeue = true,
    };
    s_queue_len++;
}

esp_err_t word_review(uint32_t id, word_review_result_t result)
{
    esp_err_t g = book_guard();
    if (g != ESP_OK) return g;

    char spelling[WORD_SPELLING_MAX] = { 0 };
    bool is_requeue = false;
    uint8_t cur_rq_count = 0;
    uint32_t found_idx = UINT32_MAX;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (size_t i = 0; i < s_count; i++) {
        if (s_index[i].id == id) {
            found_idx = (uint32_t)i;
            strlcpy(spelling, s_index[i].spelling, sizeof(spelling));
            break;
        }
    }
    if (found_idx == UINT32_MAX) {
        xSemaphoreGive(s_lock);
        return ESP_ERR_NOT_FOUND;
    }
    if (s_have_last_served && s_last_served.idx == found_idx) {
        is_requeue = s_last_served.is_requeue;
        cur_rq_count = s_last_served.requeue_count;
    }

    const int64_t now = now_stamp();
    if (!is_requeue) {
        word_mem_entry_t *m = mem_get_or_create_locked(spelling);
        if (m != NULL) {
            apply_ssp_schedule_locked(m, result, now);
        }
    }

    /* Same-session re-queue: unknown (+3 cards), fuzzy (+6 cards), capped at 3 retries. */
    if (cur_rq_count < WORD_REQUEUE_MAX) {
        if (result == WORD_REVIEW_UNKNOWN) {
            requeue_insert_locked(found_idx, (uint8_t)(cur_rq_count + 1), 3);
        } else if (result == WORD_REVIEW_FUZZY) {
            requeue_insert_locked(found_idx, (uint8_t)(cur_rq_count + 1), 6);
        }
    }
    xSemaphoreGive(s_lock);

    if (!is_requeue) {
        record_daily_activity();
        (void)word_history_append(id, spelling, result);
        (void)word_save_progress_async();
    }

    (void)sys_event_post_to(WORD_EVENT, WORD_EVENT_REVIEWED, &id, sizeof(id));
    (void)sys_notify("word_updated", "{\"reason\":\"review\"}");
    return ESP_OK;
}

esp_err_t word_review_by_spelling(const char *spelling, word_review_result_t result,
                                  int64_t at_ts)
{
    if (!s_initialized || spelling == NULL || spelling[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    const int64_t ts = (at_ts > 0) ? at_ts : now_stamp();
    uint32_t id = 0;

    char lower[WORD_SPELLING_MAX];
    const uint32_t h = fnv1a_lower(spelling, lower, sizeof(lower));
    char short_lower[32];
    strlcpy(short_lower, lower, sizeof(short_lower));

    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (size_t i = 0; i < s_count; i++) {
        if (s_index[i].hash == h && strcmp(s_index[i].spelling, short_lower) == 0) {
            id = s_index[i].id;
            break;
        }
    }
    word_mem_entry_t *m = mem_get_or_create_locked(spelling);
    if (m == NULL) {
        xSemaphoreGive(s_lock);
        return ESP_ERR_NO_MEM;
    }
    /* Ignore stale offline replay older than an already synced review. */
    if (m->reviewed_at > 0 && at_ts > 0 && at_ts <= m->reviewed_at) {
        xSemaphoreGive(s_lock);
        return ESP_OK;
    }
    apply_ssp_schedule_locked(m, result, ts);
    xSemaphoreGive(s_lock);

    record_daily_activity();
    (void)word_history_append(id, spelling, result);
    (void)word_save_progress_async();
    (void)sys_event_post_to(WORD_EVENT, WORD_EVENT_REVIEWED, &id, sizeof(id));
    (void)sys_notify("word_updated", "{\"reason\":\"review\"}");
    return ESP_OK;
}

/* ------------------------------------------------------------------------ */
/* Push card to desktop UI                                                   */
/* ------------------------------------------------------------------------ */

esp_err_t word_push_card(const word_item_t *item, bool speak)
{
    if (!s_initialized || item == NULL || item->spelling[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_pushed_card = *item;
    apply_mem_to_item_locked(&s_pushed_card);
    s_pushed_card.in_notebook = nb_contains_locked(s_pushed_card.spelling);
    s_pushed_valid = true;
    s_pushed_speak = speak;
    xSemaphoreGive(s_lock);

    (void)sys_event_post_to(WORD_EVENT, WORD_EVENT_CARD_PUSHED, &speak, sizeof(speak));
    return ESP_OK;
}

bool word_take_pushed_card(word_item_t *out, bool *speak)
{
    if (out == NULL) {
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (!s_pushed_valid) {
        xSemaphoreGive(s_lock);
        return false;
    }
    *out = s_pushed_card;
    if (speak != NULL) {
        *speak = s_pushed_speak;
    }
    s_pushed_valid = false;
    xSemaphoreGive(s_lock);
    return true;
}

/* ------------------------------------------------------------------------ */
/* Stats, quotas & reset                                                     */
/* ------------------------------------------------------------------------ */

esp_err_t word_stats(word_stats_t *out)
{
    if (out == NULL) return ESP_ERR_INVALID_ARG;
    esp_err_t g = book_guard();
    if (g != ESP_OK) return g;

    memset(out, 0, sizeof(*out));
    const int64_t now = now_stamp();

    xSemaphoreTake(s_lock, portMAX_DELAY);
    out->total = s_count;
    for (size_t i = 0; i < s_count; i++) {
        word_mem_entry_t *m = mem_find_locked(s_index[i].spelling, s_index[i].hash);
        if (m == NULL || m->review_count == 0) {
            out->new_words++;
        } else {
            if (m->next_review_ts <= now) {
                out->due++;
            }
            if (m->level >= 3) {
                out->learned++;
            }
        }
    }
    out->notebook_count = s_nb_count;
    out->memory_total = s_mem_count;
    out->known_total = s_known_total;
    out->fuzzy_total = s_fuzzy_total;
    out->unknown_total = s_unknown_total;
    out->reviewed_total = s_known_total + s_fuzzy_total + s_unknown_total;
    xSemaphoreGive(s_lock);

    out->today_reviewed = word_get_today_reviewed();
    out->streak_days = word_get_streak_days();
    return ESP_OK;
}

uint32_t word_get_daily_count(void)
{
    return s_daily_new;
}

esp_err_t word_set_daily_count(uint32_t count)
{
    if (count < 1) count = 1;
    if (count > 200) count = 200;
    s_daily_new = count;
    (void)sys_config_set_i32(SYS_KEY_WORD_DAILY, (int32_t)count);
    if (book_guard() == ESP_OK) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        build_queue_locked();
        xSemaphoreGive(s_lock);
    }
    (void)word_save_progress_async();
    (void)sys_notify("word_updated", "{\"reason\":\"config\"}");
    return ESP_OK;
}

uint32_t word_get_daily_review_max(void)
{
    return s_daily_review_max;
}

esp_err_t word_set_daily_review_max(uint32_t count)
{
    if (count < 5) count = 5;
    if (count > 300) count = 300;
    s_daily_review_max = count;
    (void)sys_config_set_i32(SYS_KEY_WORD_REV_MAX, (int32_t)count);
    if (book_guard() == ESP_OK) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        build_queue_locked();
        xSemaphoreGive(s_lock);
    }
    (void)word_save_progress_async();
    (void)sys_notify("word_updated", "{\"reason\":\"config\"}");
    return ESP_OK;
}

esp_err_t word_reset_progress(void)
{
    esp_err_t g = book_guard();
    if (g != ESP_OK) return g;

    /* Reset memory entries belonging to the active book only! */
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (size_t i = 0; i < s_count; i++) {
        word_mem_entry_t *m = mem_find_locked(s_index[i].spelling, s_index[i].hash);
        if (m != NULL) {
            m->level = 0;
            m->review_count = 0;
            m->last_result = 0;
            m->difficulty = WORD_SSP_D_DEFAULT;
            m->halflife = 0.0f;
            m->next_review_ts = 0;
            m->reviewed_at = 0;
        }
    }
    build_queue_locked();
    xSemaphoreGive(s_lock);

    (void)word_save_progress_async();
    (void)sys_notify("word_updated", "{\"reason\":\"reset\"}");
    return ESP_OK;
}
