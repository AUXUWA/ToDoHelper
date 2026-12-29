/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file ui_core.h
 * @brief L2 UI framework: page registry, navigation, status bar, LVGL locking.
 *
 * Design rules (docs/TODOHELPER_FRAMEWORK.md):
 *   - one LVGL screen owned by ui_core; pages never call lv_screen_load()/create
 *     their own screen, they fill the container handed to create();
 *   - every LVGL access happens in the LVGL task. Other tasks use ui_lock() or
 *     ui_run_async();
 *   - pages receive service events through ui_event_bind(), which marshals the
 *     event into the LVGL task and calls ui_page_t::on_event.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_event.h"
#include "lvgl.h"

#include "sys_utils.h"
#include "th_bsp.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------------ */
/* Pages                                                                     */
/* ------------------------------------------------------------------------ */

/**
 * @brief Page identifiers.
 *
 * The order must match docs/TODOHELPER_REQUIREMENTS.md 10.1 and the page table
 * in components/ui_pages/ui_pages.c.
 */
typedef enum {
    UI_PAGE_SPLASH = 0,   /**< boot banner + init progress */
    UI_PAGE_HOME,         /**< card style main menu */
    UI_PAGE_WIFI,         /**< scan list / password / status sub-views */
    UI_PAGE_TODO,         /**< todo list */
    UI_PAGE_TODO_DETAIL,  /**< todo detail + sync state */
    UI_PAGE_WEATHER,      /**< weather */
    UI_PAGE_CALENDAR,     /**< month calendar */
    UI_PAGE_WORD,         /**< word flashcards */
    UI_PAGE_AI_CHAT,      /**< AI chat (P2) */
    UI_PAGE_SETTINGS,     /**< settings */
    UI_PAGE_IDLE_FACE,    /**< idle eyes animation */
    UI_PAGE_FOCUS,        /**< pomodoro / focus timer */
    UI_PAGE_SITE,         /**< personal blog & GitHub heatmap */
    UI_PAGE_MAX,
} ui_page_id_t;

/**
 * @brief One entry of the page table.
 *
 * Only @c id and @c create are mandatory. Pages are created lazily on first
 * show, unless @c keep_alive is set (used by the idle face, which must react to
 * events even while another page is visible).
 */
typedef struct {
    ui_page_id_t id;
    const char *name;
    /** Build the page inside @p parent. Called once, in the LVGL task. */
    esp_err_t (*create)(lv_obj_t *parent);
    /** Optional teardown when the page is removed from the cache. */
    esp_err_t (*destroy)(void);
    /** Page became visible. */
    esp_err_t (*on_show)(void);
    /** Page stopped being visible. */
    esp_err_t (*on_hide)(void);
    /** Bound service/system event, already marshalled into the LVGL task. */
    esp_err_t (*on_event)(int32_t event_id, void *data);
    /** Called periodically while the page is visible (0 = disabled). */
    esp_err_t (*on_tick)(void);
    uint32_t tick_period_ms;
} ui_page_t;

/**
 * @brief Bring up the UI root: theme, fonts, status bar, LVGL lock, tick timer.
 *
 * Must be called after th_bsp_init() and after sys_events_init().
 */
esp_err_t ui_core_init(void);

/**
 * @brief Register a page table. May be called more than once for extra modules;
 *        later registrations must not reuse an existing ui_page_id_t.
 */
esp_err_t ui_page_register(const ui_page_t *pages, size_t count);

/**
 * @brief Look up a registered page; NULL when not registered.
 */
const ui_page_t *ui_page_get(ui_page_id_t id);

/**
 * @brief Switch to a page. Creates it on first use.
 *
 * Safe to call from any task.
 */
esp_err_t ui_page_switch(ui_page_id_t id);

/** @brief Currently visible page, UI_PAGE_MAX when none. */
ui_page_id_t ui_page_current(void);

/**
 * @brief Container of a page (its create() parent), or NULL when not created.
 *        Only valid while holding the LVGL lock.
 */
lv_obj_t *ui_page_parent(ui_page_id_t id);

/** @brief Push the current page and switch to @p id. */
esp_err_t ui_nav_push(ui_page_id_t id);

/** @brief Return to the previous page; no-op when the stack is empty. */
esp_err_t ui_nav_back(void);

/** @brief True when there is a page to go back to. */
bool ui_nav_can_back(void);

/**
 * @brief Observer called after a page switch completed.
 *
 * @p from is the page that was visible (UI_PAGE_MAX on the very first switch),
 * @p to is the page that is now visible. The hook runs inside the switch, i.e.
 * in the LVGL task for every UI-originated navigation and with the LVGL lock
 * held for the rare service-originated switch, so it may touch widgets.
 *
 * There is exactly one hook; passing NULL removes it.
 */
typedef void (*ui_page_change_fn_t)(ui_page_id_t from, ui_page_id_t to);

/** @brief Install (or clear) the page-change hook. */
esp_err_t ui_core_set_page_change_hook(ui_page_change_fn_t fn);

/* ------------------------------------------------------------------------ */
/* Threading                                                                 */
/* ------------------------------------------------------------------------ */

/**
 * @brief Take the LVGL lock (recursive, so nesting inside a callback is safe).
 */
bool ui_lock(int32_t timeout_ms);

/** @brief Release the LVGL lock. */
void ui_unlock(void);

/**
 * @brief Run @p fn in the LVGL task, from any task.
 *
 * @p arg is passed through unchanged; @p fn runs with the LVGL lock held and
 * must not block.
 */
esp_err_t ui_run_async(void (*fn)(void *arg), void *arg);

/* ------------------------------------------------------------------------ */
/* Event binding                                                             */
/* ------------------------------------------------------------------------ */

/**
 * @brief UI event handler, always invoked in the LVGL task.
 *
 * @p data points at a ui_core owned copy of the event payload and is only valid
 * for the duration of the call.
 */
typedef esp_err_t (*ui_event_fn_t)(int32_t event_id, void *data);

/**
 * @brief Deliver (base, event_id) to @p page's on_event, in the LVGL task.
 *
 * One handler per event base is registered on the shared loop; ui_core copies
 * @p data_size payload bytes, marshals them with lv_async_call() and drops the
 * event when the UI is too busy (these are notifications, not a transport).
 *
 * @param data_size Payload bytes to copy; pass 0 for events without a payload.
 */
esp_err_t ui_event_bind(esp_event_base_t base, int32_t event_id, ui_page_id_t page,
                        size_t data_size);

/** @brief Convenience: bind every event id of @p base to @p page. */
esp_err_t ui_event_bind_all(esp_event_base_t base, ui_page_id_t page, size_t data_size);

/**
 * @brief Like ui_event_bind(), but the payload is a NUL terminated string.
 *
 * @p max_len is the capacity of the publisher's buffer, not the length of the
 * current message. ui_core copies only `strnlen(data, max_len) + 1` bytes, so a
 * 1 KB binding declaration no longer makes every streamed chunk copy (and read)
 * 1 KB, and the queued node shrinks with the actual text. Use this only when
 * the publisher really posts a NUL terminated string (`strlen(s) + 1`).
 */
esp_err_t ui_event_bind_str(esp_event_base_t base, int32_t event_id, ui_page_id_t page,
                            size_t max_len);

/**
 * @brief Subscribe a plain handler to a shared-loop event, marshalled into the
 *        LVGL task. Used by ui_core itself and by non-page UI modules such as
 *        idle_face.
 */
esp_err_t ui_event_subscribe(esp_event_base_t base, int32_t event_id, size_t data_size,
                             ui_event_fn_t handler);

/** @brief String payload variant of ui_event_subscribe(); see ui_event_bind_str(). */
esp_err_t ui_event_subscribe_str(esp_event_base_t base, int32_t event_id, size_t max_len,
                                 ui_event_fn_t handler);

/* ------------------------------------------------------------------------ */
/* Common widgets                                                            */
/* ------------------------------------------------------------------------ */

/**
 * @brief Rounded card with an optional title.
 *
 * @param[out] out_body Optional; receives the child container for content.
 * @return the card object, or NULL on allocation failure.
 */
lv_obj_t *ui_card_create(lv_obj_t *parent, const char *title, lv_obj_t **out_body);

/**
 * @brief Transient bottom message. Auto-hides after 2 s; safe from any task.
 */
esp_err_t ui_toast(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/**
 * @brief Show a persistent message box. @p on_close may be NULL.
 *
 * The box is clamped to the screen and its body scrolls, so a long message stays
 * fully readable instead of growing off the panel.
 */
lv_obj_t *ui_dialog(const char *title, const char *text,
                    const char *ok_text, lv_event_cb_t on_close, void *user_data);

/**
 * @brief Confirmation dialog for a destructive action: a cancel button and a
 *        confirm button.
 *
 * ## Why this is not ui_dialog()
 *
 * ui_dialog() registers the close handler **before** the caller's callback on
 * the *same* footer button. lv_msgbox_close() is a synchronous lv_obj_delete(),
 * and LVGL marks the event as "the target was deleted"
 * (lv_event.c: lv_event_mark_deleted()), which aborts the remaining callbacks
 * of that very click - so the caller's on_close never runs. That is why
 * ui_dialog()'s on_close must be treated as unreliable.
 *
 * Here the two actions live on two different buttons, and the confirm callback
 * receives the message box itself, so it can do its business first and close
 * the box afterwards. Never "close, then work" in the same click: the box
 * deletion marks the event deleted and the work would be skipped as well.
 *
 * The confirm button is drawn in UI_COLOR_DANGER and the cancel button in the
 * muted surface colour - this helper exists for destructive confirmations
 * ("delete this todo?"), not for neutral questions.
 *
 * @param title        Title line.
 * @param text         Body text; the box is clamped to the screen and the text
 *                     scrolls, so a long body stays readable.
 * @param ok_text      Label of the confirm button.
 * @param cancel_text  Label of the cancel button.
 * @param on_ok        Confirm callback; may be NULL, in which case the confirm
 *                     button only closes the box.
 * @param user_data    Caller payload. It is stored **on the message box**, so
 *                     the callback can fetch it with lv_obj_get_user_data(mbox);
 *                     the callback's own event user data is the message box.
 *
 * @return The msgbox, or NULL when the UI lock could not be taken.
 */
lv_obj_t *ui_dialog_confirm(const char *title, const char *text,
                            const char *ok_text, const char *cancel_text,
                            lv_event_cb_t on_ok, void *user_data);

/**
 * @brief Message box that displays a long copyable secret (e.g. the auth token).
 *
 * Splits the content into @p lead_in, a highlighted @p secret, and a muted
 * @p note, so the value the user must copy is actually visible instead of being
 * described in prose. Wraps long secrets and clamps the box to the screen.
 *
 * @return The msgbox, or NULL when @p secret is NULL or the UI lock is held.
 */
lv_obj_t *ui_dialog_secret(const char *title, const char *lead_in, const char *secret,
                           const char *note, const char *ok_text);

/**
 * @brief Hand the font manager an in-flash copy of the CJK TTF (optional).
 *
 * main/ passes the memory-mapped `assets` partition entry here right after
 * ui_assets_init(). With it, FreeType is served the bytes straight from flash
 * (zero copy) instead of the manager reading 1.25 MB off the SD card at every
 * boot. The pointer must stay valid for the lifetime of the process; NULL (or
 * a partition without the file, e.g. after an OTA that did not rewrite assets)
 * keeps the storage path, which still works - it is just slower.
 *
 * Call before ui_core_init(); ui_fonts_reload() picks up a later change too.
 */
void ui_fonts_set_builtin_blob(const void *data, size_t len);

/** @brief Screen size helpers (kept here so pages never hardcode 800x480). */
int32_t ui_screen_width(void);
int32_t ui_screen_height(void);

/** @brief Height of the status bar in pixels. */
int32_t ui_statusbar_height(void);

/* ------------------------------------------------------------------------ */
/* Status bar                                                                */
/* ------------------------------------------------------------------------ */

/**
 * @brief Refresh the status bar from sys_status_get().
 *
 * ui_core subscribes to SYS_EVENT_STATUS_CHANGED and calls this automatically,
 * so pages never need to.
 */
esp_err_t ui_statusbar_refresh(void);

/**
 * @brief Reload status bar display preferences (telemetry pill, clock seconds)
 *        from NVS and trigger an immediate refresh.
 */
void ui_statusbar_reload_config(void);

/** @brief Text shown when the wall clock has never been synchronised. */
#define UI_STATUS_TIME_UNSYNCED "时间未同步"

/* ------------------------------------------------------------------------ */
/* Night mode (auto-dim & quiet hours)                                       */
/* ------------------------------------------------------------------------ */

/** @brief True when night mode is enabled and the local clock is inside quiet hours. */
bool ui_night_mode_is_quiet(void);

/** @brief Re-evaluate night mode immediately (e.g. after settings/API update). */
void ui_night_mode_refresh(void);

/** @brief Mark that the user manually changed brightness during the current night window. */
void ui_night_mode_note_manual_brightness(void);

#ifdef __cplusplus
}
#endif
