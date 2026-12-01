/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file word_service.h
 * @brief FR5: Self-maintained SD-card wordbooks (.jsonl / .json), cross-book
 *        spelling-keyed SSP-MMC spaced repetition, session re-queue, personal
 *        notebook, and LAN/mobile app sync.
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

ESP_EVENT_DECLARE_BASE(WORD_EVENT);

typedef enum {
    WORD_EVENT_LOADED = 0,     /**< payload: size_t word count */
    WORD_EVENT_REVIEWED,       /**< payload: uint32_t word id */
    WORD_EVENT_PROGRESS_SAVED, /**< no payload */
    WORD_EVENT_LOAD_FAILED,    /**< payload: esp_err_t */
    WORD_EVENT_BOOK_LOADING,   /**< no payload */
    WORD_EVENT_CARD_PUSHED,    /**< payload: bool speak */
    WORD_EVENT_BOOKS_CHANGED,  /**< no payload */
} word_event_id_t;

typedef enum {
    WORD_BOOK_LOADING = 0,
    WORD_BOOK_READY,
    WORD_BOOK_FAILED,
} word_book_state_t;

typedef enum {
    WORD_REVIEW_UNKNOWN = 0,
    WORD_REVIEW_FUZZY,
    WORD_REVIEW_KNOWN,
} word_review_result_t;

#define WORD_SPELLING_MAX   64
#define WORD_PHONETIC_MAX   64
#define WORD_MEANING_MAX    256
#define WORD_EXAMPLE_MAX    256
#define WORD_EXAMPLE_CN_MAX 256
#define WORD_NOTE_MAX       192

#define WORD_BOOK_NAME_MAX  32
#define WORD_BOOK_TITLE_MAX 96

/** Upper bound on indexed words per book (12,000 * ~48B ~= 576 KB PSRAM). */
#define WORD_MAX_ITEMS 12000

/** Built-in default starter book name (without extension). */
#define WORD_DEFAULT_BOOK "cet6"
/** Personal vocabulary notebook book name (always editable). */
#define WORD_NOTEBOOK_NAME "notebook"

/** Default daily new words & review ceiling. */
#define WORD_DEFAULT_DAILY_COUNT 15
#define WORD_DEFAULT_REVIEW_MAX  60

typedef struct {
    uint32_t id;
    char spelling[WORD_SPELLING_MAX];
    char phonetic[WORD_PHONETIC_MAX];
    char meaning[WORD_MEANING_MAX];
    char example[WORD_EXAMPLE_MAX];
    char example_cn[WORD_EXAMPLE_CN_MAX];
    char note[WORD_NOTE_MAX];
    uint8_t level;            /**< 0 (new) .. 5 (well known) */
    uint8_t difficulty;       /**< SSP-MMC difficulty 1..18 */
    float halflife;           /**< SSP-MMC halflife in days */
    uint16_t review_count;
    int64_t next_review_ts;   /**< Unix seconds */
    int64_t reviewed_at;      /**< Last review timestamp */
    bool in_notebook;         /**< True if present in words/notebook.jsonl */
    bool is_requeue;          /**< True if this appearance is a same-session retry */
    uint8_t requeue_count;    /**< Times re-queued in current session */
} word_item_t;

typedef struct {
    char name[WORD_BOOK_NAME_MAX];     /**< slug without extension */
    char title[WORD_BOOK_TITLE_MAX];   /**< display title from _meta or name */
    size_t word_count;
    size_t file_size;
    bool is_jsonl;
    bool is_active;
    bool is_notebook;
    bool is_builtin;
} word_book_info_t;

typedef struct {
    size_t total;
    size_t new_words;
    size_t due;
    size_t learned;
    size_t notebook_count;
    size_t memory_total;     /**< total distinct words tracked across all books */
    uint32_t reviewed_total;
    uint32_t known_total;
    uint32_t fuzzy_total;
    uint32_t unknown_total;
    uint32_t today_reviewed;
    uint32_t streak_days;
} word_stats_t;

/* ---- Lifecycle & book management ----------------------------------------- */

esp_err_t word_service_init(void);
word_book_state_t word_book_state(void);
esp_err_t word_book_error(void);

esp_err_t word_reload(void);
esp_err_t word_reload_async(void);
const char *word_get_book(void);
const char *word_get_book_title(void);
esp_err_t word_set_book(const char *book);
size_t word_count(void);

/** List all .jsonl / .json wordbooks under <app_dir>/words/. */
esp_err_t word_list_books(word_book_info_t *out, size_t max, size_t *count);

/** Delete a custom wordbook (protects active fallback & notebook). */
esp_err_t word_delete_book(const char *book);

/** Validate a book slug: [a-zA-Z0-9_-], 1..31 chars. */
bool word_book_name_valid(const char *name);

/** Browse/search cards from any book on SD card (offset/limit/optional substring q). */
esp_err_t word_browse_book(const char *book, size_t offset, size_t limit,
                           const char *query, word_item_t *out, size_t *count,
                           size_t *total_matched);

/* ---- Queue & Review ------------------------------------------------------ */

esp_err_t word_get_today(word_item_t *out, size_t max, size_t *count);
esp_err_t word_next(word_item_t *out);
esp_err_t word_get(uint32_t id, word_item_t *out);
esp_err_t word_find_by_spelling(const char *spelling, word_item_t *out);
esp_err_t word_restart_queue(void);
esp_err_t word_queue_position(size_t *position, size_t *total);

/** Grade a card by id in active book (updates SSP-MMC + session re-queue). */
esp_err_t word_review(uint32_t id, word_review_result_t result);

/**
 * @brief Grade/sync a word by spelling (used by Mobile App & offline replay).
 * @param at_ts Review timestamp (0 = now). Ignored if older than existing memory.
 */
esp_err_t word_review_by_spelling(const char *spelling, word_review_result_t result,
                                  int64_t at_ts);

/* ---- Personal Notebook (words/notebook.jsonl) ---------------------------- */

bool word_notebook_contains(const char *spelling);
size_t word_notebook_count(void);
esp_err_t word_notebook_upsert(const word_item_t *item);
esp_err_t word_notebook_remove(const char *spelling);

/* ---- Push card to desktop UI --------------------------------------------- */

esp_err_t word_push_card(const word_item_t *item, bool speak);
bool word_take_pushed_card(word_item_t *out, bool *speak);

/* ---- Memory persistence, backup & stats ---------------------------------- */

esp_err_t word_save_progress(void);
esp_err_t word_save_progress_async(void);
esp_err_t word_stats(word_stats_t *out);
esp_err_t word_reset_progress(void);

/** Export all cross-book memory records as JSON (caller frees with free()). */
esp_err_t word_memory_export_json(char **out_json, size_t *out_len);

/** Merge-import memory JSON (newer reviewed_at wins). */
esp_err_t word_memory_import_json(const char *json, size_t *imported_count);

uint32_t word_get_streak_days(void);
uint32_t word_get_today_reviewed(void);
uint32_t word_get_daily_count(void);
esp_err_t word_set_daily_count(uint32_t count);
uint32_t word_get_daily_review_max(void);
esp_err_t word_set_daily_review_max(uint32_t count);

const char *word_review_name(word_review_result_t result);
bool word_review_from_name(const char *name, word_review_result_t *out);

/* ---- Study history (words/review_log.jsonl) ------------------------------ */

typedef struct {
    uint32_t id;
    char spelling[WORD_SPELLING_MAX];
    uint8_t result;
    int64_t at;
} word_review_log_entry_t;

esp_err_t word_history_append(uint32_t id, const char *spelling,
                              word_review_result_t result);
esp_err_t word_history_read(word_review_log_entry_t *out, size_t max,
                            size_t *count, bool today_only);
esp_err_t word_history_clear(void);

/* ---- HTTP registration --------------------------------------------------- */

esp_err_t word_service_register_http(void);

#ifdef __cplusplus
}
#endif
