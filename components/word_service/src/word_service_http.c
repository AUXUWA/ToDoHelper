/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file word_service_http.c
 * @brief Self-maintained wordbook REST endpoints: flashcard review, offline
 *        batch sync, multi-book management, 4 KB streaming upload, notebook
 *        CRUD, cross-book memory backup/merge, and push-to-desktop.
 */

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "http_router.h"
#include "storage_manager.h"
#include "sys_utils.h"
#include "word_service.h"

static const char *TAG = "word_http";

#define WORD_UPLOAD_MAX_BYTES    (6 * 1024 * 1024)
#define WORD_UPLOAD_CHUNK_SZ     4096
#define WORD_UPLOAD_IDLE_MAX_MS  15000
#define WORD_UPLOAD_WALL_MAX_MS  180000
#define WORD_MEM_IMPORT_MAX      (512 * 1024)
#define WORD_MEM_IMPORT_WALL_MS  60000

/* ------------------------------------------------------------------------ */
/* JSON helpers                                                              */
/* ------------------------------------------------------------------------ */

static cJSON *word_to_json(const word_item_t *w)
{
    cJSON *obj = cJSON_CreateObject();
    if (obj == NULL) {
        return NULL;
    }
    cJSON_AddNumberToObject(obj, "id", (double)w->id);
    cJSON_AddStringToObject(obj, "spelling", w->spelling);
    cJSON_AddStringToObject(obj, "phonetic", w->phonetic);
    cJSON_AddStringToObject(obj, "meaning", w->meaning);
    cJSON_AddStringToObject(obj, "example", w->example);
    cJSON_AddStringToObject(obj, "example_cn", w->example_cn);
    cJSON_AddStringToObject(obj, "note", w->note);
    cJSON_AddNumberToObject(obj, "level", w->level);
    cJSON_AddNumberToObject(obj, "difficulty", w->difficulty);
    cJSON_AddNumberToObject(obj, "halflife", (double)w->halflife);
    cJSON_AddNumberToObject(obj, "review_count", w->review_count);
    cJSON_AddNumberToObject(obj, "next_review_ts", (double)w->next_review_ts);
    cJSON_AddNumberToObject(obj, "reviewed_at", (double)w->reviewed_at);
    cJSON_AddBoolToObject(obj, "in_notebook", w->in_notebook);
    cJSON_AddBoolToObject(obj, "is_requeue", w->is_requeue);
    cJSON_AddNumberToObject(obj, "requeue_count", w->requeue_count);
    return obj;
}

static cJSON *stats_to_json(const word_stats_t *st)
{
    cJSON *obj = cJSON_CreateObject();
    if (obj == NULL) {
        return NULL;
    }
    cJSON_AddNumberToObject(obj, "total", (double)st->total);
    cJSON_AddNumberToObject(obj, "new", (double)st->new_words);
    cJSON_AddNumberToObject(obj, "due", (double)st->due);
    cJSON_AddNumberToObject(obj, "learned", (double)st->learned);
    cJSON_AddNumberToObject(obj, "notebook_count", (double)st->notebook_count);
    cJSON_AddNumberToObject(obj, "memory_total", (double)st->memory_total);
    cJSON_AddNumberToObject(obj, "reviewed_total", (double)st->reviewed_total);
    cJSON_AddNumberToObject(obj, "known_total", (double)st->known_total);
    cJSON_AddNumberToObject(obj, "fuzzy_total", (double)st->fuzzy_total);
    cJSON_AddNumberToObject(obj, "unknown_total", (double)st->unknown_total);
    cJSON_AddNumberToObject(obj, "today_reviewed", (double)st->today_reviewed);
    cJSON_AddNumberToObject(obj, "streak_days", (double)st->streak_days);
    cJSON_AddStringToObject(obj, "book", word_get_book());
    cJSON_AddStringToObject(obj, "book_title", word_get_book_title());
    cJSON_AddNumberToObject(obj, "daily_count", (double)word_get_daily_count());
    cJSON_AddNumberToObject(obj, "daily_new", (double)word_get_daily_count());
    cJSON_AddNumberToObject(obj, "daily_target", (double)word_get_daily_count());
    cJSON_AddNumberToObject(obj, "daily_review_max", (double)word_get_daily_review_max());
    return obj;
}

static esp_err_t reply_book_err(httpd_req_t *req, esp_err_t err, const char *ctx)
{
    if (err == ESP_ERR_NOT_FINISHED) {
        return http_reply_unavailable(req, "the wordbook is still loading");
    }
    return http_reply_esp_error(req, err, ctx);
}

static void url_decode_inplace(char *s)
{
    char *r = s;
    char *w = s;
    while (*r != '\0') {
        if (*r == '%' && isxdigit((unsigned char)r[1]) && isxdigit((unsigned char)r[2])) {
            char hex[3] = { r[1], r[2], '\0' };
            *w++ = (char)strtol(hex, NULL, 16);
            r += 3;
        } else if (*r == '+') {
            *w++ = ' ';
            r++;
        } else {
            *w++ = *r++;
        }
    }
    *w = '\0';
}

/* ------------------------------------------------------------------------ */
/* Core flashcard endpoints                                                  */
/* ------------------------------------------------------------------------ */

static esp_err_t today_get_handler(httpd_req_t *req)
{
    int64_t lim_q = 0;
    size_t limit = word_get_daily_count() + word_get_daily_review_max();
    if (http_query_get_i64(req, "limit", &lim_q) && lim_q > 0) {
        limit = (size_t)lim_q;
    }
    if (limit > 100) limit = 100;
    if (limit < 10) limit = 10;

    word_item_t *words = heap_caps_calloc_prefer(limit, sizeof(word_item_t), 2,
                                                 MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (words == NULL) {
        return http_reply_esp_error(req, ESP_ERR_NO_MEM, "today's words");
    }

    size_t count = 0;
    esp_err_t err = word_get_today(words, limit, &count);
    if (err != ESP_OK) {
        heap_caps_free(words);
        return reply_book_err(req, err, "today's words");
    }

    cJSON *root = cJSON_CreateObject();
    cJSON *arr = cJSON_CreateArray();
    if (root == NULL || arr == NULL) {
        heap_caps_free(words);
        cJSON_Delete(root);
        cJSON_Delete(arr);
        return http_reply_esp_error(req, ESP_ERR_NO_MEM, "today's words");
    }
    cJSON_AddItemToObject(root, "items", arr);
    for (size_t i = 0; i < count; i++) {
        cJSON *o = word_to_json(&words[i]);
        if (o != NULL) cJSON_AddItemToArray(arr, o);
    }
    heap_caps_free(words);

    cJSON_AddNumberToObject(root, "count", (double)count);
    cJSON_AddStringToObject(root, "book", word_get_book());
    cJSON_AddStringToObject(root, "book_title", word_get_book_title());
    cJSON_AddNumberToObject(root, "server_ts", (double)sys_time_ts());

    word_stats_t st;
    if (word_stats(&st) == ESP_OK) {
        cJSON *so = stats_to_json(&st);
        if (so != NULL) cJSON_AddItemToObject(root, "stats", so);
    }

    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    err = http_reply_ok(req, json);
    cJSON_free(json);
    return err;
}

static esp_err_t stats_get_handler(httpd_req_t *req)
{
    word_stats_t st;
    esp_err_t err = word_stats(&st);
    if (err != ESP_OK) {
        return reply_book_err(req, err, "word stats");
    }
    cJSON *obj = stats_to_json(&st);
    if (obj == NULL) {
        return http_reply_esp_error(req, ESP_ERR_NO_MEM, "word stats");
    }
    char *json = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    err = http_reply_ok(req, json);
    cJSON_free(json);
    return err;
}

static esp_err_t next_get_handler(httpd_req_t *req)
{
    word_item_t *word = heap_caps_calloc_prefer(1, sizeof(word_item_t), 2,
                                                MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (word == NULL) {
        return http_reply_esp_error(req, ESP_ERR_NO_MEM, "next word");
    }
    esp_err_t err = word_next(word);
    if (err == ESP_ERR_NOT_FOUND) {
        heap_caps_free(word);
        return http_reply_err(req, 404, "no words loaded");
    }
    if (err != ESP_OK) {
        heap_caps_free(word);
        return reply_book_err(req, err, "next word");
    }
    cJSON *obj = word_to_json(word);
    heap_caps_free(word);
    if (obj == NULL) {
        return http_reply_esp_error(req, ESP_ERR_NO_MEM, "next word");
    }
    size_t pos = 0, total = 0;
    (void)word_queue_position(&pos, &total);
    cJSON_AddNumberToObject(obj, "position", (double)pos);
    cJSON_AddNumberToObject(obj, "queue_total", (double)total);

    char *json = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    err = http_reply_ok(req, json);
    cJSON_free(json);
    return err;
}

static esp_err_t review_by_id_handler(httpd_req_t *req)
{
    uint32_t id = 0;
    if (!http_path_segment_u32(req, 3, &id)) {
        return http_reply_bad_request(req, "invalid word id");
    }
    char *body = NULL;
    if (http_read_body(req, &body, NULL) != ESP_OK) {
        return http_reply_bad_request(req, "missing body");
    }
    cJSON *root = sys_json_parse(body, 16);
    free(body);
    if (root == NULL) {
        return http_reply_bad_request(req, "invalid json");
    }
    const cJSON *res = cJSON_GetObjectItemCaseSensitive(root, "result");
    word_review_result_t grade;
    if (!cJSON_IsString(res) || !word_review_from_name(res->valuestring, &grade)) {
        cJSON_Delete(root);
        return http_reply_bad_request(req, "field 'result' must be known|fuzzy|unknown");
    }
    cJSON_Delete(root);

    esp_err_t err = word_review(id, grade);
    if (err == ESP_ERR_NOT_FOUND) {
        return http_reply_not_found(req);
    }
    if (err != ESP_OK) {
        return http_reply_esp_error(req, err, "review word");
    }

    word_item_t *w = heap_caps_calloc_prefer(1, sizeof(word_item_t), 2,
                                             MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (w == NULL || word_get(id, w) != ESP_OK) {
        heap_caps_free(w);
        return http_reply_ok(req, NULL);
    }
    cJSON *obj = word_to_json(w);
    heap_caps_free(w);
    char *json = obj ? cJSON_PrintUnformatted(obj) : NULL;
    cJSON_Delete(obj);
    err = http_reply_ok(req, json);
    cJSON_free(json);
    return err;
}

/**
 * POST /api/v1/words/review
 * Single: {"spelling":"abandon","result":"known","at":1796000000}
 * Batch (offline replay): {"items":[{"spelling":"...","result":"...","at":...}, ...]}
 */
static esp_err_t review_spelling_handler(httpd_req_t *req)
{
    char *body = NULL;
    if (http_read_body(req, &body, NULL) != ESP_OK) {
        return http_reply_bad_request(req, "missing or too large body");
    }
    cJSON *root = sys_json_parse(body, 16);
    free(body);
    if (root == NULL) {
        return http_reply_bad_request(req, "invalid json");
    }

    size_t applied = 0;
    const cJSON *items = cJSON_GetObjectItemCaseSensitive(root, "items");
    if (cJSON_IsArray(items)) {
        const cJSON *el = NULL;
        cJSON_ArrayForEach(el, items) {
            if (!cJSON_IsObject(el)) continue;
            const cJSON *sp = cJSON_GetObjectItemCaseSensitive(el, "spelling");
            const cJSON *res = cJSON_GetObjectItemCaseSensitive(el, "result");
            const cJSON *at = cJSON_GetObjectItemCaseSensitive(el, "at");
            word_review_result_t grade;
            if (!cJSON_IsString(sp) || !cJSON_IsString(res) ||
                !word_review_from_name(res->valuestring, &grade)) {
                continue;
            }
            const int64_t ts = cJSON_IsNumber(at) ? (int64_t)at->valuedouble : 0;
            if (word_review_by_spelling(sp->valuestring, grade, ts) == ESP_OK) {
                applied++;
            }
        }
    } else {
        const cJSON *sp = cJSON_GetObjectItemCaseSensitive(root, "spelling");
        const cJSON *res = cJSON_GetObjectItemCaseSensitive(root, "result");
        const cJSON *at = cJSON_GetObjectItemCaseSensitive(root, "at");
        word_review_result_t grade;
        if (!cJSON_IsString(sp) || !cJSON_IsString(res) ||
            !word_review_from_name(res->valuestring, &grade)) {
            cJSON_Delete(root);
            return http_reply_bad_request(req, "spelling and result (known|fuzzy|unknown) required");
        }
        const int64_t ts = cJSON_IsNumber(at) ? (int64_t)at->valuedouble : 0;
        if (word_review_by_spelling(sp->valuestring, grade, ts) == ESP_OK) {
            applied = 1;
        }
    }
    cJSON_Delete(root);

    char resp[96];
    snprintf(resp, sizeof(resp), "{\"applied\":%u,\"today_reviewed\":%lu,\"streak_days\":%lu}",
             (unsigned)applied, (unsigned long)word_get_today_reviewed(),
             (unsigned long)word_get_streak_days());
    return http_reply_ok(req, resp);
}

static esp_err_t config_post_handler(httpd_req_t *req)
{
    char *body = NULL;
    if (http_read_body(req, &body, NULL) != ESP_OK) {
        return http_reply_bad_request(req, "missing body");
    }
    cJSON *root = sys_json_parse(body, 16);
    free(body);
    if (root == NULL) {
        return http_reply_bad_request(req, "invalid json");
    }

    const cJSON *f = cJSON_GetObjectItemCaseSensitive(root, "daily_new");
    if (f == NULL) f = cJSON_GetObjectItemCaseSensitive(root, "daily_count");
    if (cJSON_IsNumber(f)) {
        (void)word_set_daily_count((uint32_t)f->valuedouble);
    }

    f = cJSON_GetObjectItemCaseSensitive(root, "daily_review_max");
    if (cJSON_IsNumber(f)) {
        (void)word_set_daily_review_max((uint32_t)f->valuedouble);
    }

    f = cJSON_GetObjectItemCaseSensitive(root, "book");
    if (cJSON_IsString(f) && f->valuestring[0] != '\0') {
        if (!word_book_name_valid(f->valuestring)) {
            cJSON_Delete(root);
            return http_reply_bad_request(req, "invalid book name");
        }
        (void)word_set_book(f->valuestring);
    }

    f = cJSON_GetObjectItemCaseSensitive(root, "reset");
    if (cJSON_IsTrue(f)) {
        (void)word_reset_progress();
    }

    f = cJSON_GetObjectItemCaseSensitive(root, "restart");
    if (cJSON_IsTrue(f)) {
        (void)word_restart_queue();
    }

    cJSON_Delete(root);

    char resp[192];
    snprintf(resp, sizeof(resp),
             "{\"book\":\"%s\",\"daily_new\":%lu,\"daily_count\":%lu,\"daily_review_max\":%lu}",
             word_get_book(), (unsigned long)word_get_daily_count(),
             (unsigned long)word_get_daily_count(), (unsigned long)word_get_daily_review_max());
    return http_reply_ok(req, resp);
}

/* ------------------------------------------------------------------------ */
/* Multi-book management + 4 KB streaming upload                             */
/* ------------------------------------------------------------------------ */

static esp_err_t books_list_handler(httpd_req_t *req)
{
    word_book_info_t *books = heap_caps_calloc_prefer(32, sizeof(word_book_info_t), 2,
                                                      MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (books == NULL) {
        return http_reply_esp_error(req, ESP_ERR_NO_MEM, "list books");
    }
    size_t count = 0;
    esp_err_t err = word_list_books(books, 32, &count);
    if (err != ESP_OK) {
        heap_caps_free(books);
        return http_reply_esp_error(req, err, "list books");
    }

    cJSON *root = cJSON_CreateObject();
    cJSON *arr = cJSON_CreateArray();
    cJSON_AddStringToObject(root, "active", word_get_book());
    cJSON_AddItemToObject(root, "items", arr);
    for (size_t i = 0; i < count; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "name", books[i].name);
        cJSON_AddStringToObject(o, "title", books[i].title);
        cJSON_AddNumberToObject(o, "word_count", (double)books[i].word_count);
        cJSON_AddNumberToObject(o, "file_size", (double)books[i].file_size);
        cJSON_AddBoolToObject(o, "is_jsonl", books[i].is_jsonl);
        cJSON_AddBoolToObject(o, "is_active", books[i].is_active);
        cJSON_AddBoolToObject(o, "is_notebook", books[i].is_notebook);
        cJSON_AddBoolToObject(o, "is_builtin", books[i].is_builtin);
        cJSON_AddItemToArray(arr, o);
    }
    heap_caps_free(books);

    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    err = http_reply_ok(req, json);
    cJSON_free(json);
    return err;
}

static esp_err_t books_select_handler(httpd_req_t *req)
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
    const cJSON *b = cJSON_GetObjectItemCaseSensitive(root, "book");
    if (!cJSON_IsString(b) || !word_book_name_valid(b->valuestring)) {
        cJSON_Delete(root);
        return http_reply_bad_request(req, "invalid book name");
    }
    char book_name[WORD_BOOK_NAME_MAX];
    strlcpy(book_name, b->valuestring, sizeof(book_name));
    cJSON_Delete(root);

    esp_err_t err = word_set_book(book_name);
    if (err != ESP_OK) {
        return http_reply_esp_error(req, err, "select book");
    }
    char resp[96];
    snprintf(resp, sizeof(resp), "{\"book\":\"%s\",\"loading\":true}", book_name);
    return http_reply_ok(req, resp);
}

typedef struct {
    httpd_req_t *req;
    char name[WORD_BOOK_NAME_MAX];
    char abspath[192];
    char abspath_tmp[200];
    size_t total;
    int64_t activate;
} book_upload_ctx_t;

static void book_upload_worker(void *arg)
{
    book_upload_ctx_t *ctx = (book_upload_ctx_t *)arg;
    httpd_req_t *req = ctx->req;

    char *chunk = heap_caps_malloc_prefer(WORD_UPLOAD_CHUNK_SZ, 2,
                                          MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (chunk == NULL) {
        (void)http_reply_esp_error(req, ESP_ERR_NO_MEM, "upload buffer");
        goto done;
    }

    FILE *fp = fopen(ctx->abspath_tmp, "wb");
    if (fp == NULL) {
        heap_caps_free(chunk);
        (void)http_reply_esp_error(req, ESP_FAIL, "open temp file");
        goto done;
    }

    const int64_t start_ms = sys_time_ms();
    int64_t last_rx_ms = start_ms;
    size_t received = 0;
    size_t lines = 0;
    bool first_byte_ok = false;
    bool io_err = false;
    bool timed_out = false;

    while (received < ctx->total) {
        const int64_t now_ms = sys_time_ms();
        if ((now_ms - start_ms) > WORD_UPLOAD_WALL_MAX_MS ||
            (now_ms - last_rx_ms) > WORD_UPLOAD_IDLE_MAX_MS) {
            timed_out = true;
            io_err = true;
            break;
        }
        const size_t want = (ctx->total - received > WORD_UPLOAD_CHUNK_SZ)
                                ? WORD_UPLOAD_CHUNK_SZ : (ctx->total - received);
        const int got = httpd_req_recv(req, chunk, want);
        if (got <= 0) {
            if (got == HTTPD_SOCK_ERR_TIMEOUT) {
                continue;
            }
            io_err = true;
            break;
        }
        last_rx_ms = sys_time_ms();
        if (!first_byte_ok) {
            for (int i = 0; i < got; i++) {
                const unsigned char c = (unsigned char)chunk[i];
                if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == 0xEF ||
                    c == 0xBB || c == 0xBF) {
                    continue;
                }
                first_byte_ok = (c == '{' || c == '[');
                break;
            }
            if (!first_byte_ok) {
                io_err = true;
                break;
            }
        }
        for (int i = 0; i < got; i++) {
            if (chunk[i] == '\n') lines++;
        }
        if (fwrite(chunk, 1, (size_t)got, fp) != (size_t)got) {
            io_err = true;
            break;
        }
        received += (size_t)got;
    }
    fclose(fp);
    heap_caps_free(chunk);

    if (io_err || received != ctx->total) {
        (void)remove(ctx->abspath_tmp);
        const char *msg = timed_out ? "upload timed out"
                                    : (first_byte_ok ? "upload interrupted" : "invalid JSON/JSONL content");
        (void)http_reply_bad_request(req, msg);
        goto done;
    }

    (void)remove(ctx->abspath);
    if (rename(ctx->abspath_tmp, ctx->abspath) != 0) {
        (void)remove(ctx->abspath_tmp);
        (void)http_reply_esp_error(req, ESP_FAIL, "promote uploaded wordbook");
        goto done;
    }

    SYS_LOGI(TAG, "uploaded wordbook '%s' (%u bytes, ~%u lines)",
             ctx->name, (unsigned)received, (unsigned)lines);

    if (ctx->activate > 0) {
        (void)word_set_book(ctx->name);
    } else if (strcmp(ctx->name, word_get_book()) == 0) {
        (void)word_reload_async();
    }
    (void)sys_event_post_to(WORD_EVENT, WORD_EVENT_BOOKS_CHANGED, NULL, 0);
    (void)sys_notify("word_updated", "{\"reason\":\"upload\"}");

    char resp[160];
    snprintf(resp, sizeof(resp), "{\"name\":\"%s\",\"bytes\":%u,\"lines\":%u,\"activated\":%s}",
             ctx->name, (unsigned)received, (unsigned)lines, (ctx->activate > 0) ? "true" : "false");
    (void)http_reply_ok(req, resp);

done:
    (void)httpd_req_async_handler_complete(req);
    free(ctx);
    vTaskDelete(NULL);
}

/**
 * POST /api/v1/words/books/upload?name=<slug>[&format=jsonl|json][&activate=1]
 * Streams up to 6 MB directly to SD card in an async task so httpd stays responsive.
 */
static esp_err_t books_upload_handler(httpd_req_t *req)
{
    if (!storage_available()) {
        return http_reply_unavailable(req, "storage unavailable");
    }

    char name[WORD_BOOK_NAME_MAX] = { 0 };
    if (!http_query_get(req, "name", name, sizeof(name)) || !word_book_name_valid(name)) {
        return http_reply_bad_request(req, "query ?name=<a-z0-9_-> required");
    }

    char fmt[16] = "jsonl";
    (void)http_query_get(req, "format", fmt, sizeof(fmt));
    const bool is_json = (strcmp(fmt, "json") == 0);

    const size_t total = req->content_len;
    if (total == 0 || total > WORD_UPLOAD_MAX_BYTES) {
        return http_reply_bad_request(req, "file empty or exceeds 6 MB limit");
    }

    (void)storage_mkdir_p("words");
    char rel[96], rel_tmp[104];
    snprintf(rel, sizeof(rel), "words/%s.%s", name, is_json ? "json" : "jsonl");
    snprintf(rel_tmp, sizeof(rel_tmp), "words/%s.%s.new", name, is_json ? "json" : "jsonl");

    book_upload_ctx_t *ctx = calloc(1, sizeof(*ctx));
    if (ctx == NULL) {
        return http_reply_esp_error(req, ESP_ERR_NO_MEM, "upload ctx");
    }
    strlcpy(ctx->name, name, sizeof(ctx->name));
    ctx->total = total;
    (void)http_query_get_i64(req, "activate", &ctx->activate);

    if (storage_abspath(rel, ctx->abspath, sizeof(ctx->abspath)) != ESP_OK ||
        storage_abspath(rel_tmp, ctx->abspath_tmp, sizeof(ctx->abspath_tmp)) != ESP_OK) {
        free(ctx);
        return http_reply_esp_error(req, ESP_FAIL, "upload path");
    }

    if (httpd_req_async_handler_begin(req, &ctx->req) != ESP_OK) {
        free(ctx);
        return http_reply_unavailable(req, "async upload unavailable");
    }

    if (xTaskCreate(book_upload_worker, "th_wb_up", 5120, ctx, 4, NULL) != pdPASS) {
        (void)http_reply_unavailable(ctx->req, "no memory for upload task");
        (void)httpd_req_async_handler_complete(ctx->req);
        free(ctx);
        return ESP_OK;
    }

    return ESP_OK;
}

static esp_err_t books_delete_handler(httpd_req_t *req)
{
    char name[WORD_BOOK_NAME_MAX] = { 0 };
    if (!http_path_segment(req, 4, name, sizeof(name)) || !word_book_name_valid(name)) {
        return http_reply_bad_request(req, "invalid book name");
    }
    esp_err_t err = word_delete_book(name);
    if (err == ESP_ERR_NOT_FOUND) return http_reply_not_found(req);
    if (err == ESP_ERR_INVALID_STATE) {
        return http_reply_bad_request(req, "cannot delete built-in or notebook wordbook");
    }
    if (err != ESP_OK) return http_reply_esp_error(req, err, "delete book");
    return http_reply_ok(req, "{\"deleted\":true}");
}

static esp_err_t books_items_handler(httpd_req_t *req)
{
    char name[WORD_BOOK_NAME_MAX] = { 0 };
    if (!http_path_segment(req, 4, name, sizeof(name)) || !word_book_name_valid(name)) {
        return http_reply_bad_request(req, "invalid book name");
    }

    int64_t off_q = 0, lim_q = 30;
    (void)http_query_get_i64(req, "offset", &off_q);
    (void)http_query_get_i64(req, "limit", &lim_q);
    if (off_q < 0) off_q = 0;
    if (lim_q < 1) lim_q = 1;
    if (lim_q > 60) lim_q = 60;

    char query[64] = { 0 };
    if (http_query_get(req, "q", query, sizeof(query))) {
        url_decode_inplace(query);
    }

    word_item_t *items = heap_caps_calloc_prefer((size_t)lim_q, sizeof(word_item_t), 2,
                                                 MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (items == NULL) {
        return http_reply_esp_error(req, ESP_ERR_NO_MEM, "browse book");
    }

    size_t count = 0, total = 0;
    esp_err_t err = word_browse_book(name, (size_t)off_q, (size_t)lim_q,
                                     query[0] ? query : NULL, items, &count, &total);
    if (err != ESP_OK) {
        heap_caps_free(items);
        if (err == ESP_ERR_NOT_FOUND) return http_reply_not_found(req);
        return http_reply_esp_error(req, err, "browse book");
    }

    cJSON *root = cJSON_CreateObject();
    cJSON *arr = cJSON_CreateArray();
    cJSON_AddStringToObject(root, "book", name);
    cJSON_AddNumberToObject(root, "offset", (double)off_q);
    cJSON_AddNumberToObject(root, "total", (double)total);
    cJSON_AddItemToObject(root, "items", arr);
    for (size_t i = 0; i < count; i++) {
        cJSON *o = word_to_json(&items[i]);
        if (o != NULL) cJSON_AddItemToArray(arr, o);
    }
    heap_caps_free(items);

    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    err = http_reply_ok(req, json);
    cJSON_free(json);
    return err;
}

/* ------------------------------------------------------------------------ */
/* Personal notebook CRUD + Push to desktop + Memory backup/merge            */
/* ------------------------------------------------------------------------ */

static esp_err_t notebook_upsert_handler(httpd_req_t *req)
{
    char *body = NULL;
    if (http_read_body(req, &body, NULL) != ESP_OK) {
        return http_reply_bad_request(req, "missing body");
    }
    cJSON *root = sys_json_parse(body, 12);
    free(body);
    if (root == NULL) {
        return http_reply_bad_request(req, "invalid json");
    }

    const cJSON *sp = cJSON_GetObjectItemCaseSensitive(root, "spelling");
    if (!cJSON_IsString(sp) || sp->valuestring[0] == '\0') {
        cJSON_Delete(root);
        return http_reply_bad_request(req, "field 'spelling' required");
    }

    word_item_t *item = heap_caps_calloc_prefer(1, sizeof(word_item_t), 2,
                                                MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (item == NULL) {
        cJSON_Delete(root);
        return http_reply_esp_error(req, ESP_ERR_NO_MEM, "notebook upsert");
    }
    /* Pre-fill from active book if matching spelling exists. */
    if (word_find_by_spelling(sp->valuestring, item) != ESP_OK) {
        memset(item, 0, sizeof(*item));
        strlcpy(item->spelling, sp->valuestring, sizeof(item->spelling));
    }

    const cJSON *f;
    if ((f = cJSON_GetObjectItemCaseSensitive(root, "phonetic")) && cJSON_IsString(f))
        strlcpy(item->phonetic, f->valuestring, sizeof(item->phonetic));
    if ((f = cJSON_GetObjectItemCaseSensitive(root, "meaning")) && cJSON_IsString(f))
        strlcpy(item->meaning, f->valuestring, sizeof(item->meaning));
    if ((f = cJSON_GetObjectItemCaseSensitive(root, "example")) && cJSON_IsString(f))
        strlcpy(item->example, f->valuestring, sizeof(item->example));
    if ((f = cJSON_GetObjectItemCaseSensitive(root, "example_cn")) && cJSON_IsString(f))
        strlcpy(item->example_cn, f->valuestring, sizeof(item->example_cn));
    if ((f = cJSON_GetObjectItemCaseSensitive(root, "note")) && cJSON_IsString(f))
        strlcpy(item->note, f->valuestring, sizeof(item->note));
    cJSON_Delete(root);

    esp_err_t err = word_notebook_upsert(item);
    char resp[128];
    snprintf(resp, sizeof(resp), "{\"spelling\":\"%s\",\"notebook_count\":%u}",
             item->spelling, (unsigned)word_notebook_count());
    heap_caps_free(item);
    if (err != ESP_OK) {
        return http_reply_esp_error(req, err, "notebook upsert");
    }
    return http_reply_ok(req, resp);
}

static esp_err_t notebook_delete_handler(httpd_req_t *req)
{
    char spelling[WORD_SPELLING_MAX] = { 0 };
    if (!http_path_segment(req, 4, spelling, sizeof(spelling)) || spelling[0] == '\0') {
        return http_reply_bad_request(req, "missing spelling");
    }
    url_decode_inplace(spelling);
    esp_err_t err = word_notebook_remove(spelling);
    if (err == ESP_ERR_NOT_FOUND) return http_reply_not_found(req);
    if (err != ESP_OK) return http_reply_esp_error(req, err, "notebook remove");

    char resp[96];
    snprintf(resp, sizeof(resp), "{\"removed\":true,\"notebook_count\":%u}",
             (unsigned)word_notebook_count());
    return http_reply_ok(req, resp);
}

static esp_err_t memory_export_handler(httpd_req_t *req)
{
    char *json = NULL;
    size_t len = 0;
    esp_err_t err = word_memory_export_json(&json, &len);
    if (err != ESP_OK) {
        return http_reply_esp_error(req, err, "export memory");
    }
    err = http_reply_ok(req, json);
    heap_caps_free(json);
    return err;
}

typedef struct {
    httpd_req_t *req;
    size_t total;
} mem_import_ctx_t;

static void memory_import_worker(void *arg)
{
    mem_import_ctx_t *ctx = (mem_import_ctx_t *)arg;
    httpd_req_t *req = ctx->req;

    char *buf = heap_caps_malloc_prefer(ctx->total + 1, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (buf == NULL) {
        (void)http_reply_esp_error(req, ESP_ERR_NO_MEM, "import memory");
        goto done;
    }

    const int64_t start_ms = sys_time_ms();
    int64_t last_rx_ms = start_ms;
    size_t got_total = 0;
    while (got_total < ctx->total) {
        const int64_t now_ms = sys_time_ms();
        if ((now_ms - start_ms) > WORD_MEM_IMPORT_WALL_MS ||
            (now_ms - last_rx_ms) > WORD_UPLOAD_IDLE_MAX_MS) {
            heap_caps_free(buf);
            (void)http_reply_bad_request(req, "receive timed out");
            goto done;
        }
        const int got = httpd_req_recv(req, buf + got_total, ctx->total - got_total);
        if (got <= 0) {
            if (got == HTTPD_SOCK_ERR_TIMEOUT) {
                continue;
            }
            heap_caps_free(buf);
            (void)http_reply_bad_request(req, "receive failed");
            goto done;
        }
        last_rx_ms = sys_time_ms();
        got_total += (size_t)got;
    }
    buf[got_total] = '\0';

    size_t merged = 0;
    const esp_err_t err = word_memory_import_json(buf, &merged);
    heap_caps_free(buf);
    if (err != ESP_OK) {
        (void)http_reply_bad_request(req, "invalid memory JSON");
        goto done;
    }
    (void)word_save_progress_async();
    (void)sys_notify("word_updated", "{\"reason\":\"memory_import\"}");

    char resp[64];
    snprintf(resp, sizeof(resp), "{\"merged\":%u}", (unsigned)merged);
    (void)http_reply_ok(req, resp);

done:
    (void)httpd_req_async_handler_complete(req);
    free(ctx);
    vTaskDelete(NULL);
}

static esp_err_t memory_import_handler(httpd_req_t *req)
{
    const size_t total = req->content_len;
    if (total == 0 || total > WORD_MEM_IMPORT_MAX) {
        return http_reply_bad_request(req, "memory payload empty or > 512 KB");
    }

    mem_import_ctx_t *ctx = calloc(1, sizeof(*ctx));
    if (ctx == NULL) {
        return http_reply_esp_error(req, ESP_ERR_NO_MEM, "import memory");
    }
    ctx->total = total;

    if (httpd_req_async_handler_begin(req, &ctx->req) != ESP_OK) {
        free(ctx);
        return http_reply_unavailable(req, "async import unavailable");
    }

    if (xTaskCreate(memory_import_worker, "th_wb_mem", 6144, ctx, 4, NULL) != pdPASS) {
        (void)http_reply_unavailable(ctx->req, "no memory for import task");
        (void)httpd_req_async_handler_complete(ctx->req);
        free(ctx);
        return ESP_OK;
    }
    return ESP_OK;
}

static esp_err_t push_card_handler(httpd_req_t *req)
{
    char *body = NULL;
    if (http_read_body(req, &body, NULL) != ESP_OK) {
        return http_reply_bad_request(req, "missing body");
    }
    cJSON *root = sys_json_parse(body, 12);
    free(body);
    if (root == NULL) {
        return http_reply_bad_request(req, "invalid json");
    }

    const cJSON *sp = cJSON_GetObjectItemCaseSensitive(root, "spelling");
    if (!cJSON_IsString(sp) || sp->valuestring[0] == '\0') {
        cJSON_Delete(root);
        return http_reply_bad_request(req, "field 'spelling' required");
    }

    word_item_t *item = heap_caps_calloc_prefer(1, sizeof(word_item_t), 2,
                                                MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (item == NULL) {
        cJSON_Delete(root);
        return http_reply_esp_error(req, ESP_ERR_NO_MEM, "push card");
    }
    if (word_find_by_spelling(sp->valuestring, item) != ESP_OK) {
        memset(item, 0, sizeof(*item));
        strlcpy(item->spelling, sp->valuestring, sizeof(item->spelling));
    }
    const cJSON *f;
    if ((f = cJSON_GetObjectItemCaseSensitive(root, "phonetic")) && cJSON_IsString(f))
        strlcpy(item->phonetic, f->valuestring, sizeof(item->phonetic));
    if ((f = cJSON_GetObjectItemCaseSensitive(root, "meaning")) && cJSON_IsString(f))
        strlcpy(item->meaning, f->valuestring, sizeof(item->meaning));
    if ((f = cJSON_GetObjectItemCaseSensitive(root, "example")) && cJSON_IsString(f))
        strlcpy(item->example, f->valuestring, sizeof(item->example));
    if ((f = cJSON_GetObjectItemCaseSensitive(root, "example_cn")) && cJSON_IsString(f))
        strlcpy(item->example_cn, f->valuestring, sizeof(item->example_cn));
    if ((f = cJSON_GetObjectItemCaseSensitive(root, "note")) && cJSON_IsString(f))
        strlcpy(item->note, f->valuestring, sizeof(item->note));
    const bool speak = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "speak"));
    cJSON_Delete(root);

    esp_err_t err = word_push_card(item, speak);
    heap_caps_free(item);
    if (err != ESP_OK) {
        return http_reply_esp_error(req, err, "push card");
    }
    return http_reply_ok(req, "{\"pushed\":true}");
}

/* ------------------------------------------------------------------------ */
/* Study history endpoints                                                   */
/* ------------------------------------------------------------------------ */

static esp_err_t history_get_handler(httpd_req_t *req)
{
    int64_t lim_q = 60, today_q = 0;
    (void)http_query_get_i64(req, "limit", &lim_q);
    (void)http_query_get_i64(req, "today", &today_q);
    if (lim_q < 1) lim_q = 1;
    if (lim_q > 120) lim_q = 120;

    word_review_log_entry_t *entries = heap_caps_calloc_prefer(
        (size_t)lim_q, sizeof(word_review_log_entry_t), 2,
        MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (entries == NULL) {
        return http_reply_esp_error(req, ESP_ERR_NO_MEM, "word history");
    }

    size_t count = 0;
    esp_err_t err = word_history_read(entries, (size_t)lim_q, &count, today_q > 0);
    if (err != ESP_OK) {
        heap_caps_free(entries);
        return http_reply_esp_error(req, err, "word history");
    }

    cJSON *root = cJSON_CreateObject();
    cJSON *arr = cJSON_CreateArray();
    cJSON_AddItemToObject(root, "items", arr);
    cJSON_AddNumberToObject(root, "count", (double)count);
    for (size_t i = 0; i < count; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "id", (double)entries[i].id);
        cJSON_AddStringToObject(o, "spelling", entries[i].spelling);
        cJSON_AddStringToObject(o, "result",
                                word_review_name((word_review_result_t)entries[i].result));
        cJSON_AddNumberToObject(o, "at", (double)entries[i].at);
        cJSON_AddItemToArray(arr, o);
    }
    heap_caps_free(entries);

    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    err = http_reply_ok(req, json);
    cJSON_free(json);
    return err;
}

static esp_err_t history_post_handler(httpd_req_t *req)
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
    const bool clear = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "clear"));
    cJSON_Delete(root);
    if (!clear) {
        return http_reply_bad_request(req, "set clear:true");
    }
    (void)word_history_clear();
    return http_reply_ok(req, "{\"cleared\":true}");
}

/* ------------------------------------------------------------------------ */
/* Route registration                                                        */
/* ------------------------------------------------------------------------ */

esp_err_t word_service_register_http(void)
{
    static const struct {
        const char *path;
        httpd_method_t method;
        http_route_handler_t handler;
    } routes[] = {
        { "/api/v1/words/today",         HTTP_GET,    today_get_handler },
        { "/api/v1/words/stats",         HTTP_GET,    stats_get_handler },
        { "/api/v1/words/next",          HTTP_GET,    next_get_handler },
        { "/api/v1/words/review",        HTTP_POST,   review_spelling_handler },
        { "/api/v1/words/*/review",      HTTP_POST,   review_by_id_handler },
        { "/api/v1/words/config",        HTTP_POST,   config_post_handler },
        { "/api/v1/words/history",       HTTP_GET,    history_get_handler },
        { "/api/v1/words/history",       HTTP_POST,   history_post_handler },
        { "/api/v1/words/books",         HTTP_GET,    books_list_handler },
        { "/api/v1/words/books/select",  HTTP_POST,   books_select_handler },
        { "/api/v1/words/books/upload",  HTTP_POST,   books_upload_handler },
        { "/api/v1/words/books/*/items", HTTP_GET,    books_items_handler },
        { "/api/v1/words/books/*",       HTTP_DELETE, books_delete_handler },
        { "/api/v1/words/notebook",      HTTP_POST,   notebook_upsert_handler },
        { "/api/v1/words/notebook/*",    HTTP_DELETE, notebook_delete_handler },
        { "/api/v1/words/memory",        HTTP_GET,    memory_export_handler },
        { "/api/v1/words/memory",        HTTP_POST,   memory_import_handler },
        { "/api/v1/words/push",          HTTP_POST,   push_card_handler },
    };

    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
        esp_err_t err = http_router_register(routes[i].path, routes[i].method, routes[i].handler);
        if (err != ESP_OK) {
            SYS_LOGE(TAG, "failed to register %s: %s", routes[i].path, esp_err_to_name(err));
            return err;
        }
    }
    return ESP_OK;
}
