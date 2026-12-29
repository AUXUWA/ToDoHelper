/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file page_settings.c
 * @brief Dark-gallery 2-column Bento settings center for 800x480 touchscreen.
 *
 * Layout (zero outer scroll, 772x408 usable canvas):
 *   - Header (44 px): [Back] "设置"
 *   - Split Row (flex_grow=1):
 *       Left Nav Rail (192 px): 5 category buttons
 *         0. 显示与待机  (brightness, idle brightness, timeout, never-sleep, night mode)
 *         1. AI 与语音   (wake-word "你好小智" toggle, API key, model, rounds, prompt)
 *         2. 时间与单词  (timezone presets, NTP sync, city, wordbook, daily count)
 *         3. 网络与安全  (web console URL, HTTP auth token)
 *         4. 设备信息    (firmware, IDF, IP, MAC, storage, timezone, weather, reboot)
 *       Right Detail Pane (flex_grow=1, ~568 px, vertically scrollable):
 *         Only the active category's card(s) are instantiated at a time,
 *         cutting peak internal RAM usage from ~42 KB (182 widgets) to < 8 KB.
 *
 * Rules preserved:
 *   - No blocking flash/NVS or codec/WakeNet calls inside LVGL callbacks
 *     (delegated to internal-stack one-shot tasks, AGENT.md 9.0.1).
 *   - Strict dirty-checking on every label/button update.
 *   - Dynamic content destroyed on_hide and on category switch.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ai_service.h"
#include "cloud_relay.h"
#include "idle_face.h"
#include "schedule_service.h"
#include "calendar_service.h"
#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_random.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "pages_internal.h"
#include "storage_manager.h"
#include "sync_server.h"
#include "th_bsp.h"
#include "voice_service.h"
#include "weather_service.h"
#include "wifi_manager.h"
#include "word_service.h"

static const char *TAG = "page_settings";

/* ------------------------------------------------------------------------ */
/* Categories                                                                */
/* ------------------------------------------------------------------------ */

typedef enum {
    SET_TAB_DISPLAY = 0,
    SET_TAB_AI_VOICE,
    SET_TAB_TIME_WORD,
    SET_TAB_SECURITY,
    SET_TAB_DEVICE,
    SET_TAB_COUNT,
} settings_tab_t;

static const char *const s_tab_names[SET_TAB_COUNT] = {
    "显示与待机",
    "AI 与语音",
    "时间与单词",
    "网络与安全",
    "设备信息",
};

static settings_tab_t s_active_tab = SET_TAB_DISPLAY;
static lv_obj_t *s_nav_btn[SET_TAB_COUNT];
static lv_obj_t *s_detail_pane;
static bool s_content_built;
static int32_t s_scroll_y;

/* ------------------------------------------------------------------------ */
/* Widget state (reset whenever right pane is cleared)                       */
/* ------------------------------------------------------------------------ */

/* ---- Display card ---- */
static lv_obj_t *s_never_sleep_btn;
static lv_obj_t *s_idle_timeout_slider;
static lv_obj_t *s_idle_timeout_val;
static lv_obj_t *s_night_toggle_btn;
static lv_obj_t *s_night_brt_btn;
static lv_obj_t *s_night_start_btn;
static lv_obj_t *s_night_end_btn;
static lv_obj_t *s_idle_style_btn;
static lv_obj_t *s_idle_theme_btn;
static lv_obj_t *s_idle_info_btn;
static lv_obj_t *s_idle_mood_btn;
static lv_obj_t *s_idle_touch_btn;
static lv_obj_t *s_idle_voice_btn;
static lv_obj_t *s_idle_hide_time_btn;
static lv_obj_t *s_sched_wknd_btn;
static bool s_sched_wknd_cache;
static lv_obj_t *s_show_telem_btn;
static lv_obj_t *s_clk_sec_btn;
static bool s_show_telem_cache;
static bool s_clk_sec_cache;

/* ---- AI & Voice card ---- */
static const char *const s_ai_models[2] = { "deepseek-chat", "deepseek-reasoner" };
static lv_obj_t *s_wake_btn;
static lv_obj_t *s_ai_key_label;
static lv_obj_t *s_ai_hint_label;
static lv_obj_t *s_ai_model_btn[2];
static lv_obj_t *s_ai_model_label;
static lv_obj_t *s_ai_rounds_label;
static lv_obj_t *s_ai_prompt_label;

static volatile bool s_wake_busy;
static int s_wake_btn_state = -1;
static char s_ai_key_text[16];
static char s_ai_model_text[32];
static char s_ai_model_name_text[48];
static char s_ai_rounds_text[16];
static char s_ai_prompt_text[256];

/* ---- Time & Word cards ---- */
static lv_obj_t *s_tz_state_label;
static char s_tz_state_text[64];

static lv_obj_t *s_word_book_label;
static lv_obj_t *s_word_cloud_btn;
static lv_obj_t *s_word_stats_label;
static char s_word_book_text[48];
static char s_word_cloud_text[32];
static char s_word_stats_text[96];

/* ---- Security card ---- */
static lv_obj_t *s_auth_label;
static lv_obj_t *s_url_label;
static lv_obj_t *s_relay_label;
static char s_url_text[128];
static char s_auth_text[96];
static char s_relay_text[160];

/* ---- Device info card ---- */
#define INFO_ROW_COUNT 8
static lv_obj_t *s_info_value[INFO_ROW_COUNT];
static EXT_RAM_BSS_ATTR char s_info_cache[INFO_ROW_COUNT][80];

/* ------------------------------------------------------------------------ */
/* Sliders (debounced async NVS persistence)                                 */
/* ------------------------------------------------------------------------ */

typedef struct {
    const char *title;
    int32_t value;
    int32_t min;
    int32_t max;
    void (*on_change)(int32_t value);
} setting_slider_t;

typedef struct {
    int32_t brightness;
    int32_t idle_brightness;
    int32_t idle_timeout;
    bool brightness_dirty;
    bool idle_brightness_dirty;
    bool idle_timeout_dirty;
} slider_pending_t;

static slider_pending_t s_pending;
static int32_t s_last_idle_timeout = 30;

static lv_timer_t *s_bright_timer;
static int32_t s_bright_pending;
static lv_timer_t *s_save_timer;

#define SLIDER_SAVE_FAILED_BRIGHTNESS   (1u << 0)
#define SLIDER_SAVE_FAILED_IDLE_BRIGHT  (1u << 1)
#define SLIDER_SAVE_FAILED_IDLE_TIMEOUT (1u << 2)
static uint32_t s_save_failed_mask;

typedef struct {
    int32_t brightness;
    int32_t idle_brightness;
    int32_t idle_timeout;
    bool save_brightness;
    bool save_idle_brightness;
    bool save_idle_timeout;
} slider_save_req_t;

static void slider_save_task(void *arg)
{
    slider_save_req_t *req = (slider_save_req_t *)arg;
    uint32_t failed = 0;
    if (req != NULL) {
        if (req->save_brightness) {
            if (sys_config_set_i32(SYS_KEY_BRIGHTNESS, req->brightness) != ESP_OK) {
                failed |= SLIDER_SAVE_FAILED_BRIGHTNESS;
            }
        }
        if (req->save_idle_brightness) {
            if (sys_config_set_i32(SYS_KEY_IDLE_BRIGHT, req->idle_brightness) != ESP_OK) {
                failed |= SLIDER_SAVE_FAILED_IDLE_BRIGHT;
            }
        }
        if (req->save_idle_timeout) {
            if (sys_config_set_i32(SYS_KEY_IDLE_TIMEOUT, req->idle_timeout) != ESP_OK) {
                failed |= SLIDER_SAVE_FAILED_IDLE_TIMEOUT;
            } else {
                (void)th_bsp_idle_init();
            }
        }
        free(req);
    }
    __atomic_store_n(&s_save_failed_mask, failed, __ATOMIC_RELEASE);
    vTaskDelete(NULL);
}

static void slider_save_flush(void)
{
    if (!s_pending.brightness_dirty && !s_pending.idle_brightness_dirty &&
        !s_pending.idle_timeout_dirty) {
        return;
    }

    slider_save_req_t *req = calloc(1, sizeof(*req));
    if (req == NULL) {
        SYS_LOGE(TAG, "no memory for the slider save request");
        return;
    }
    req->brightness = s_pending.brightness;
    req->idle_brightness = s_pending.idle_brightness;
    req->idle_timeout = s_pending.idle_timeout;
    req->save_brightness = s_pending.brightness_dirty;
    req->save_idle_brightness = s_pending.idle_brightness_dirty;
    req->save_idle_timeout = s_pending.idle_timeout_dirty;

    s_pending.brightness_dirty = false;
    s_pending.idle_brightness_dirty = false;
    s_pending.idle_timeout_dirty = false;

    if (xTaskCreate(slider_save_task, "th_slider", 3072, req, 3, NULL) != pdPASS) {
        s_pending.brightness_dirty = req->save_brightness;
        s_pending.idle_brightness_dirty = req->save_idle_brightness;
        s_pending.idle_timeout_dirty = req->save_idle_timeout;
        free(req);
        ui_toast("设置保存失败：无法创建任务");
    }
}

static void slider_save_tick(lv_timer_t *timer)
{
    (void)timer;
    const uint32_t failed = __atomic_exchange_n(&s_save_failed_mask, 0u, __ATOMIC_ACQ_REL);
    if (failed != 0u) {
        if ((failed & SLIDER_SAVE_FAILED_BRIGHTNESS) != 0u) {
            s_pending.brightness_dirty = true;
        }
        if ((failed & SLIDER_SAVE_FAILED_IDLE_BRIGHT) != 0u) {
            s_pending.idle_brightness_dirty = true;
        }
        if ((failed & SLIDER_SAVE_FAILED_IDLE_TIMEOUT) != 0u) {
            s_pending.idle_timeout_dirty = true;
        }
        ui_toast("设置保存失败，将重试");
    }
    slider_save_flush();
}

static void slider_save_arm(void)
{
    if (s_save_timer != NULL) {
        lv_timer_reset(s_save_timer);
    }
}

static void brightness_apply_tick(lv_timer_t *timer)
{
    lv_timer_pause(timer);
    (void)th_bsp_set_brightness((uint8_t)s_bright_pending);
}

static void brightness_changed(int32_t value)
{
    s_bright_pending = value;
    s_pending.brightness = value;
    s_pending.brightness_dirty = true;
    if (s_bright_timer != NULL) {
        lv_timer_reset(s_bright_timer);
        lv_timer_resume(s_bright_timer);
    } else {
        (void)th_bsp_set_brightness((uint8_t)value);
    }
    slider_save_arm();
}

static void idle_brightness_changed(int32_t value)
{
    s_pending.idle_brightness = value;
    s_pending.idle_brightness_dirty = true;
    slider_save_arm();
}

static void idle_timeout_changed(int32_t value)
{
    th_bsp_report_activity();
    s_pending.idle_timeout = value;
    s_pending.idle_timeout_dirty = true;
    slider_save_arm();
}

static void slider_changed_cb(lv_event_t *e)
{
    lv_obj_t *slider = lv_event_get_target(e);
    const setting_slider_t *def = (const setting_slider_t *)lv_event_get_user_data(e);
    if (def == NULL || def->on_change == NULL) {
        return;
    }
    def->on_change(lv_slider_get_value(slider));
}

#define SETTINGS_MAX_SLIDERS 4
static lv_obj_t *s_slider_objs[SETTINGS_MAX_SLIDERS];
static lv_obj_t *s_slider_values[SETTINGS_MAX_SLIDERS];
static size_t s_slider_count;
static lv_timer_t *s_slider_timer;

static void settings_tick(lv_timer_t *timer)
{
    (void)timer;
    for (size_t i = 0; i < s_slider_count; i++) {
        if (s_slider_objs[i] == NULL || s_slider_values[i] == NULL) {
            continue;
        }
        if (s_slider_objs[i] == s_idle_timeout_slider && s_pending.idle_timeout == 0) {
            continue;
        }
        const int value = (int)lv_slider_get_value(s_slider_objs[i]);
        if (value == (int)(intptr_t)lv_obj_get_user_data(s_slider_values[i])) {
            continue;
        }
        lv_obj_set_user_data(s_slider_values[i], (void *)(intptr_t)value);
        lv_label_set_text_fmt(s_slider_values[i], "%d", value);
    }
}

static setting_slider_t s_brightness = {
    .title = "屏幕亮度",
    .min = 5,
    .max = 100,
    .on_change = brightness_changed,
};
static setting_slider_t s_idle_bright = {
    .title = "待机亮度",
    .min = 5,
    .max = 100,
    .on_change = idle_brightness_changed,
};
static setting_slider_t s_idle_timeout = {
    .title = "待机超时(秒)",
    .min = 5,
    .max = 300,
    .on_change = idle_timeout_changed,
};

/* ------------------------------------------------------------------------ */
/* Shared widget helpers                                                     */
/* ------------------------------------------------------------------------ */

static lv_color_t button_fg(lv_color_t bg)
{
    return lv_color_eq(bg, UI_COLOR_PRIMARY) ? UI_COLOR_ON_PRIMARY : UI_COLOR_TEXT;
}

static lv_obj_t *add_card(lv_obj_t *parent, const char *title, lv_obj_t **out_body)
{
    lv_obj_t *card = ui_card_create(parent, title, out_body);
    if (card == NULL) {
        return NULL;
    }
    lv_obj_t *title_label = lv_obj_get_child(card, 0);
    if (title_label != NULL) {
        lv_obj_set_style_text_font(title_label, ui_font(UI_FONT_BODY), 0);
        lv_obj_set_style_text_color(title_label, UI_COLOR_PRIMARY, 0);
    }
    return card;
}

static lv_obj_t *add_row(lv_obj_t *parent)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 8, 0);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    return row;
}

static lv_obj_t *add_button(lv_obj_t *parent, const char *text, lv_event_cb_t cb,
                            const void *user_data, lv_color_t color)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_height(btn, UI_TOUCH_MIN);
    lv_obj_set_flex_grow(btn, 1);
    lv_obj_t *label = lv_label_create(btn);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_center(label);
    page_style_button(btn, color, button_fg(color), true);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, (void *)user_data);
    return btn;
}

static lv_obj_t *add_slider(lv_obj_t *parent, const setting_slider_t *def)
{
    lv_obj_t *row = add_row(parent);
    lv_obj_set_style_pad_column(row, 12, 0);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *title = lv_label_create(row);
    lv_label_set_text(title, def->title);
    lv_obj_set_style_text_font(title, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(title, UI_COLOR_TEXT, 0);
    lv_obj_set_width(title, 132);

    lv_obj_t *slider = lv_slider_create(row);
    lv_obj_set_flex_grow(slider, 1);
    lv_obj_set_height(slider, 10);
    lv_obj_set_style_bg_color(slider, UI_COLOR_SURFACE_ALT, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(slider, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(slider, UI_COLOR_PRIMARY, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(slider, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(slider, UI_COLOR_PRIMARY, LV_PART_KNOB);
    lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_border_width(slider, 2, LV_PART_KNOB);
    lv_obj_set_style_border_color(slider, UI_COLOR_BG, LV_PART_KNOB);
    lv_obj_set_style_pad_all(slider, 6, LV_PART_KNOB);
    lv_obj_set_style_shadow_width(slider, 0, LV_PART_KNOB);
    lv_slider_set_range(slider, def->min, def->max);
    lv_slider_set_value(slider, def->value, LV_ANIM_OFF);
    lv_obj_add_event_cb(slider, slider_changed_cb, LV_EVENT_VALUE_CHANGED, (void *)def);

    lv_obj_t *value = lv_label_create(row);
    lv_obj_set_width(value, 52);
    lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_font(value, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(value, UI_COLOR_PRIMARY, 0);
    lv_label_set_text_fmt(value, "%ld", (long)def->value);

    lv_obj_set_user_data(slider, value);
    return row;
}

static void label_set_cached(lv_obj_t *label, char *cache, size_t cache_size,
                             const char *text)
{
    if (label == NULL || text == NULL) {
        return;
    }
    if (cache != NULL && strcmp(cache, text) == 0) {
        return;
    }
    if (cache != NULL) {
        strlcpy(cache, text, cache_size);
    }
    lv_label_set_text(label, text);
}

static void set_button_color(lv_obj_t *btn, lv_color_t color)
{
    if (btn == NULL) {
        return;
    }
    page_style_button(btn, color, button_fg(color), true);
    lv_obj_t *lbl = lv_obj_get_child(btn, 0);
    if (lbl != NULL) {
        lv_obj_set_style_text_color(lbl, button_fg(color), 0);
    }
}

static void set_button_text(lv_obj_t *btn, char *cache, size_t cache_size, const char *text)
{
    if (btn == NULL || text == NULL) {
        return;
    }
    if (cache != NULL && strcmp(cache, text) == 0) {
        return;
    }
    if (cache != NULL) {
        strlcpy(cache, text, cache_size);
    }
    lv_obj_t *label = lv_obj_get_child(btn, 0);
    if (label != NULL) {
        lv_label_set_text(label, text);
    }
}

static lv_obj_t *add_kv_row(lv_obj_t *parent, const char *key, int index)
{
    lv_obj_t *row = add_row(parent);
    lv_obj_t *k = lv_label_create(row);
    lv_label_set_text(k, key);
    lv_obj_set_style_text_font(k, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(k, UI_COLOR_TEXT_MUTED, 0);
    lv_obj_set_width(k, 80);

    lv_obj_t *v = lv_label_create(row);
    lv_obj_set_flex_grow(v, 1);
    lv_obj_set_style_text_font(v, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(v, UI_COLOR_TEXT, 0);

    if (index >= 0 && index < INFO_ROW_COUNT) {
        s_info_value[index] = v;
    }
    return row;
}

static void add_kv_wide_row(lv_obj_t *parent, const char *key, int index)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_width(box, LV_PCT(100));
    lv_obj_set_height(box, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(box, 2, 0);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *k = lv_label_create(box);
    lv_label_set_text(k, key);
    lv_obj_set_style_text_font(k, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(k, UI_COLOR_TEXT_MUTED, 0);

    lv_obj_t *v = lv_label_create(box);
    lv_obj_set_width(v, LV_PCT(100));
    lv_label_set_long_mode(v, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(v, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(v, UI_COLOR_TEXT, 0);

    if (index >= 0 && index < INFO_ROW_COUNT) {
        s_info_value[index] = v;
    }
}

/* ------------------------------------------------------------------------ */
/* Forward declarations for card refreshers                                  */
/* ------------------------------------------------------------------------ */

static void refresh_ai_card(void);
static void refresh_word_card(void);
static void refresh_time_card(void);
static void refresh_security_card(void);
static void refresh_device_card(void);

static void refresh_active_tab(void)
{
    refresh_ai_card();
    refresh_time_card();
    refresh_word_card();
    refresh_security_card();
    refresh_device_card();
}

static void settings_refresh_async(void *arg)
{
    (void)arg;
    refresh_active_tab();
}

/* ------------------------------------------------------------------------ */
/* Display actions (never-sleep & night mode)                                */
/* ------------------------------------------------------------------------ */

static void never_sleep_ui_sync(void)
{
    const bool never_sleep = (s_pending.idle_timeout == 0);
    if (s_never_sleep_btn != NULL) {
        lv_obj_t *l = lv_obj_get_child(s_never_sleep_btn, 0);
        if (l != NULL) {
            lv_label_set_text(l, never_sleep ? "永不休眠：开" : "永不休眠：关");
        }
        set_button_color(s_never_sleep_btn,
                         never_sleep ? UI_COLOR_PRIMARY : UI_COLOR_SURFACE_ALT);
    }
    if (s_idle_timeout_slider != NULL) {
        if (never_sleep) {
            lv_obj_add_state(s_idle_timeout_slider, LV_STATE_DISABLED);
            lv_obj_set_style_opa(s_idle_timeout_slider, LV_OPA_40, 0);
        } else {
            lv_obj_remove_state(s_idle_timeout_slider, LV_STATE_DISABLED);
            lv_obj_set_style_opa(s_idle_timeout_slider, LV_OPA_COVER, 0);
            int32_t slider_val = s_pending.idle_timeout;
            if (slider_val < s_idle_timeout.min) slider_val = s_idle_timeout.min;
            if (slider_val > s_idle_timeout.max) slider_val = s_idle_timeout.max;
            lv_slider_set_value(s_idle_timeout_slider, slider_val, LV_ANIM_OFF);
        }
    }
    if (s_idle_timeout_val != NULL) {
        if (never_sleep) {
            lv_obj_set_user_data(s_idle_timeout_val, (void *)(intptr_t)-1);
            lv_label_set_text(s_idle_timeout_val, "永不");
        } else {
            const int32_t val = s_pending.idle_timeout;
            lv_obj_set_user_data(s_idle_timeout_val, (void *)(intptr_t)val);
            lv_label_set_text_fmt(s_idle_timeout_val, "%ld", (long)val);
        }
    }
}

static void never_sleep_toggle_cb(lv_event_t *e)
{
    (void)e;
    th_bsp_report_activity();
    if (s_pending.idle_timeout == 0) {
        int32_t restore = s_last_idle_timeout;
        if (restore < s_idle_timeout.min || restore > s_idle_timeout.max) {
            restore = 30;
        }
        s_pending.idle_timeout = restore;
        ui_toast("已关闭永不休眠（%ld 秒后待机）", (long)restore);
    } else {
        if (s_pending.idle_timeout >= s_idle_timeout.min &&
            s_pending.idle_timeout <= s_idle_timeout.max) {
            s_last_idle_timeout = s_pending.idle_timeout;
        }
        s_pending.idle_timeout = 0;
        ui_toast("已开启永不休眠");
    }
    s_pending.idle_timeout_dirty = true;
    never_sleep_ui_sync();
    slider_save_arm();
}

static bool s_night_en_cache;
static int32_t s_night_brt_cache = 20;
static int32_t s_night_start_cache = 23;
static int32_t s_night_end_cache = 7;
static volatile bool s_night_write_pending;

typedef struct {
    bool set_en;
    bool en;
    bool set_brt;
    int32_t brt;
    bool set_start;
    int32_t start_h;
    bool set_end;
    int32_t end_h;
} night_write_req_t;

static void night_buttons_sync(void)
{
    if (!s_night_write_pending) {
        s_night_en_cache = sys_config_get_bool_or(SYS_KEY_NIGHT_EN, false);
        s_night_brt_cache = sys_config_get_i32_or(SYS_KEY_NIGHT_BRT, 20);
        s_night_start_cache = sys_config_get_i32_or(SYS_KEY_NIGHT_START, 23);
        s_night_end_cache = sys_config_get_i32_or(SYS_KEY_NIGHT_END, 7);
    }
    const bool en = s_night_en_cache;
    const int32_t brt = s_night_brt_cache;
    if (s_night_toggle_btn != NULL) {
        lv_obj_t *l = lv_obj_get_child(s_night_toggle_btn, 0);
        if (l != NULL) {
            lv_label_set_text_fmt(l, "夜间护眼 %02ld-%02ld：%s",
                                  (long)s_night_start_cache, (long)s_night_end_cache,
                                  en ? "开" : "关");
        }
        set_button_color(s_night_toggle_btn, en ? UI_COLOR_PRIMARY : UI_COLOR_SURFACE_ALT);
    }
    if (s_night_brt_btn != NULL) {
        lv_obj_t *l = lv_obj_get_child(s_night_brt_btn, 0);
        if (l != NULL) {
            lv_label_set_text_fmt(l, "夜间亮度：%ld%%", (long)brt);
        }
    }
    if (s_night_start_btn != NULL) {
        lv_obj_t *l = lv_obj_get_child(s_night_start_btn, 0);
        if (l != NULL) {
            lv_label_set_text_fmt(l, "护眼开始：%02ld:00", (long)s_night_start_cache);
        }
    }
    if (s_night_end_btn != NULL) {
        lv_obj_t *l = lv_obj_get_child(s_night_end_btn, 0);
        if (l != NULL) {
            lv_label_set_text_fmt(l, "护眼结束：%02ld:00", (long)s_night_end_cache);
        }
    }
}

static void sched_wknd_btn_sync(void)
{
    if (s_sched_wknd_btn == NULL) {
        return;
    }
    const bool en = s_sched_wknd_cache;
    lv_obj_t *l = lv_obj_get_child(s_sched_wknd_btn, 0);
    if (l != NULL) {
        lv_label_set_text(l, en ? "课表周末：显示 (7天)" : "课表周末：隐藏 (5天)");
    }
    set_button_color(s_sched_wknd_btn, en ? UI_COLOR_PRIMARY : UI_COLOR_SURFACE_ALT);
}

static void sched_wknd_save_task(void *arg)
{
    const bool next = (bool)(intptr_t)arg;
    (void)schedule_set_show_weekend(next);
    vTaskDelete(NULL);
}

static void sched_wknd_toggle_cb(lv_event_t *e)
{
    (void)e;
    s_sched_wknd_cache = !s_sched_wknd_cache;
    sched_wknd_btn_sync();
    (void)xTaskCreate(sched_wknd_save_task, "th_sch_wk", 4096,
                      (void *)(intptr_t)s_sched_wknd_cache, 4, NULL);
    ui_toast(s_sched_wknd_cache ? "课表已开启周末显示（7天）" : "课表已隐藏周末（仅工作日）");
}

static void statusbar_prefs_btn_sync(void)
{
    if (s_show_telem_btn != NULL) {
        lv_obj_t *l = lv_obj_get_child(s_show_telem_btn, 0);
        if (l != NULL) {
            lv_label_set_text(l, s_show_telem_cache ? "状态栏遥测：开" : "状态栏遥测：关");
        }
        set_button_color(s_show_telem_btn,
                         s_show_telem_cache ? UI_COLOR_PRIMARY : UI_COLOR_SURFACE_ALT);
    }
    if (s_clk_sec_btn != NULL) {
        lv_obj_t *l = lv_obj_get_child(s_clk_sec_btn, 0);
        if (l != NULL) {
            lv_label_set_text(l, s_clk_sec_cache ? "时钟显示秒：开" : "时钟显示秒：关");
        }
        set_button_color(s_clk_sec_btn,
                         s_clk_sec_cache ? UI_COLOR_PRIMARY : UI_COLOR_SURFACE_ALT);
    }
}

typedef struct {
    bool is_sec;
    bool value;
} sb_pref_req_t;

static void statusbar_pref_save_task(void *arg)
{
    sb_pref_req_t *req = (sb_pref_req_t *)arg;
    if (req != NULL) {
        (void)sys_config_set_bool(req->is_sec ? SYS_KEY_CLOCK_SECONDS : SYS_KEY_SHOW_TELEMETRY,
                                  req->value);
        free(req);
    }
    ui_statusbar_reload_config();
    (void)sys_notify("control_changed", NULL);
    vTaskDelete(NULL);
}

static void statusbar_pref_submit(bool is_sec, bool value)
{
    sb_pref_req_t *req = calloc(1, sizeof(*req));
    if (req == NULL) {
        ui_toast("设置失败：内存不足");
        return;
    }
    req->is_sec = is_sec;
    req->value = value;
    if (xTaskCreate(statusbar_pref_save_task, "th_sb_cfg", 3072, req, 3, NULL) != pdPASS) {
        free(req);
        ui_toast("设置失败：无法创建任务");
    }
}

static void show_telem_toggle_cb(lv_event_t *e)
{
    (void)e;
    s_show_telem_cache = !s_show_telem_cache;
    statusbar_prefs_btn_sync();
    statusbar_pref_submit(false, s_show_telem_cache);
    ui_toast(s_show_telem_cache ? "已开启状态栏系统遥测" : "已关闭状态栏遥测（更省电流畅）");
}

static void clk_sec_toggle_cb(lv_event_t *e)
{
    (void)e;
    s_clk_sec_cache = !s_clk_sec_cache;
    statusbar_prefs_btn_sync();
    statusbar_pref_submit(true, s_clk_sec_cache);
    ui_toast(s_clk_sec_cache ? "状态栏时钟将显示秒" : "状态栏时钟仅显示时分（每分钟刷新）");
}

static void night_write_done_async(void *arg)
{
    (void)arg;
    s_night_write_pending = false;
    ui_night_mode_refresh();
    night_buttons_sync();
}

static void night_write_task(void *arg)
{
    night_write_req_t *req = (night_write_req_t *)arg;
    if (req != NULL) {
        if (req->set_en) {
            (void)sys_config_set_bool(SYS_KEY_NIGHT_EN, req->en);
        }
        if (req->set_brt) {
            (void)sys_config_set_i32(SYS_KEY_NIGHT_BRT, req->brt);
        }
        if (req->set_start) {
            (void)sys_config_set_i32(SYS_KEY_NIGHT_START, req->start_h);
        }
        if (req->set_end) {
            (void)sys_config_set_i32(SYS_KEY_NIGHT_END, req->end_h);
        }
        free(req);
    }
    (void)sys_notify("control_changed", NULL);
    (void)ui_run_async(night_write_done_async, NULL);
    vTaskDelete(NULL);
}

static void night_write_submit_ex(bool set_en, bool en, bool set_brt, int32_t brt,
                                  bool set_start, int32_t start_h, bool set_end, int32_t end_h)
{
    s_night_write_pending = true;
    night_write_req_t *req = calloc(1, sizeof(*req));
    if (req == NULL) {
        s_night_write_pending = false;
        ui_toast("设置失败：内存不足");
        return;
    }
    req->set_en = set_en;
    req->en = en;
    req->set_brt = set_brt;
    req->brt = brt;
    req->set_start = set_start;
    req->start_h = start_h;
    req->set_end = set_end;
    req->end_h = end_h;
    if (xTaskCreate(night_write_task, "th_night_set", 3072, req, 3, NULL) != pdPASS) {
        free(req);
        s_night_write_pending = false;
        ui_toast("设置失败：无法创建任务");
    }
}

static void night_toggle_cb(lv_event_t *e)
{
    (void)e;
    const bool next = !s_night_en_cache;
    s_night_en_cache = next;
    night_buttons_sync();
    night_write_submit_ex(true, next, false, 0, false, 0, false, 0);
    ui_toast(next ? "已开启夜间自动护眼 (%02ld:00-%02ld:00)" : "已关闭夜间自动护眼",
             (long)s_night_start_cache, (long)s_night_end_cache);
}

static void night_brt_cycle_cb(lv_event_t *e)
{
    (void)e;
    static const int32_t steps[] = { 10, 20, 35, 50 };
    const int32_t cur = s_night_brt_cache;
    int32_t next = steps[0];
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        if (steps[i] > cur) {
            next = steps[i];
            break;
        }
    }
    s_night_brt_cache = next;
    night_buttons_sync();
    night_write_submit_ex(false, false, true, next, false, 0, false, 0);
    ui_toast("夜间亮度已设为 %ld%%", (long)next);
}

static void night_start_cycle_cb(lv_event_t *e)
{
    (void)e;
    static const int32_t steps[] = { 21, 22, 23, 0, 1 };
    int32_t next = steps[0];
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        if (steps[i] == s_night_start_cache) {
            next = steps[(i + 1) % (sizeof(steps) / sizeof(steps[0]))];
            break;
        }
    }
    s_night_start_cache = next;
    night_buttons_sync();
    night_write_submit_ex(false, false, false, 0, true, next, false, 0);
    ui_toast("护眼开始时间：%02ld:00", (long)next);
}

static void night_end_cycle_cb(lv_event_t *e)
{
    (void)e;
    static const int32_t steps[] = { 6, 7, 8, 9 };
    int32_t next = steps[0];
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        if (steps[i] == s_night_end_cache) {
            next = steps[(i + 1) % (sizeof(steps) / sizeof(steps[0]))];
            break;
        }
    }
    s_night_end_cache = next;
    night_buttons_sync();
    night_write_submit_ex(false, false, false, 0, false, 0, true, next);
    ui_toast("护眼结束时间：%02ld:00", (long)next);
}

/* ------------------------------------------------------------------------ */
/* Voice wake-word & AI actions                                              */
/* ------------------------------------------------------------------------ */

static void wake_done_async(void *arg)
{
    char *msg = (char *)arg;
    s_wake_busy = false;
    s_wake_btn_state = -1;
    refresh_ai_card();
    if (msg != NULL) {
        ui_toast("%s", msg);
        free(msg);
    }
}

static void wake_apply_task(void *arg)
{
    const bool enable = ((intptr_t)arg != 0);
    const esp_err_t err = voice_service_set_wake_mode(
        enable ? VOICE_WAKE_KEYWORD : VOICE_WAKE_BUTTON);
    char *msg = malloc(96);
    if (msg != NULL) {
        if (err == ESP_OK) {
            snprintf(msg, 96, "%s",
                     enable ? "已开启唤醒词「你好小智」" : "已关闭唤醒词检测（已释放内存）");
        } else {
            snprintf(msg, 96, "唤醒词切换失败：%s", esp_err_to_name(err));
        }
    }
    (void)ui_run_async(wake_done_async, msg);
    vTaskDelete(NULL);
}

static void wake_toggle_cb(lv_event_t *e)
{
    (void)e;
    if (s_wake_busy) {
        ui_toast("正在切换唤醒词，请稍候…");
        return;
    }
    const bool next_enable = (voice_service_get_wake_mode() != VOICE_WAKE_KEYWORD);
    s_wake_busy = true;
    if (xTaskCreate(wake_apply_task, "th_wake_set", 4096,
                    (void *)(intptr_t)(next_enable ? 1 : 0), 3, NULL) != pdPASS) {
        s_wake_busy = false;
        ui_toast("切换失败：内存不足");
        return;
    }
    ui_toast(next_enable ? "正在开启唤醒词…" : "正在关闭唤醒词…");
}

#define AI_ROUNDS_MIN 1
#define AI_ROUNDS_MAX 10

typedef enum {
    AI_WRITE_MODEL = 0,
    AI_WRITE_ROUNDS,
} ai_write_kind_t;

typedef struct {
    ai_write_kind_t kind;
    char model[32];
    uint32_t rounds;
} ai_write_req_t;

static void ai_write_task(void *arg)
{
    ai_write_req_t *req = (ai_write_req_t *)arg;
    if (req != NULL) {
        if (req->kind == AI_WRITE_MODEL) {
            (void)ai_service_set_model(req->model);
        } else {
            (void)ai_service_set_history_rounds(req->rounds);
        }
        free(req);
    }
    (void)ui_run_async(settings_refresh_async, NULL);
    vTaskDelete(NULL);
}

static void ai_model_clicked_cb(lv_event_t *e)
{
    const char *model = (const char *)lv_event_get_user_data(e);
    if (model == NULL || strcmp(model, ai_service_get_model()) == 0) {
        return;
    }
    ai_write_req_t *req = calloc(1, sizeof(*req));
    if (req == NULL) {
        ui_toast("设置失败：内存不足");
        return;
    }
    req->kind = AI_WRITE_MODEL;
    strlcpy(req->model, model, sizeof(req->model));
    if (xTaskCreate(ai_write_task, "th_ai_set", 4096, req, 3, NULL) != pdPASS) {
        free(req);
        ui_toast("设置失败：无法创建任务");
    }
}

static void ai_rounds_clicked_cb(lv_event_t *e)
{
    const int delta = (int)(intptr_t)lv_event_get_user_data(e);
    int32_t rounds = (int32_t)ai_service_get_history_rounds() + delta;
    if (rounds < AI_ROUNDS_MIN) rounds = AI_ROUNDS_MIN;
    if (rounds > AI_ROUNDS_MAX) rounds = AI_ROUNDS_MAX;
    if ((uint32_t)rounds == ai_service_get_history_rounds()) {
        ui_toast(delta > 0 ? "最多保留 %d 轮" : "至少保留 %d 轮",
                 delta > 0 ? AI_ROUNDS_MAX : AI_ROUNDS_MIN);
        return;
    }
    ai_write_req_t *req = calloc(1, sizeof(*req));
    if (req == NULL) {
        ui_toast("设置失败：内存不足");
        return;
    }
    req->kind = AI_WRITE_ROUNDS;
    req->rounds = (uint32_t)rounds;
    if (xTaskCreate(ai_write_task, "th_ai_set", 4096, req, 3, NULL) != pdPASS) {
        free(req);
        ui_toast("设置失败：无法创建任务");
    }
}

static void ai_clear_clicked_cb(lv_event_t *e)
{
    (void)e;
    if (ai_service_clear_history() == ESP_OK) {
        ui_toast("对话已清空");
    } else {
        ui_toast("清空失败");
    }
}

/* ------------------------------------------------------------------------ */
/* Time & Word actions                                                       */
/* ------------------------------------------------------------------------ */

typedef struct {
    char tz[48];
} tz_request_t;

static void tz_apply_task(void *arg)
{
    tz_request_t *req = (tz_request_t *)arg;
    const esp_err_t err = calendar_set_timezone(req->tz);
    free(req);
    if (err != ESP_OK) {
        SYS_LOGW(TAG, "timezone change failed: %s", esp_err_to_name(err));
    }
    (void)ui_run_async(settings_refresh_async, NULL);
    vTaskDelete(NULL);
}

static void tz_clicked_cb(lv_event_t *e)
{
    const char *tz = (const char *)lv_event_get_user_data(e);
    if (tz == NULL) {
        return;
    }
    tz_request_t *req = calloc(1, sizeof(*req));
    if (req == NULL) {
        ui_toast("设置失败：内存不足");
        return;
    }
    strlcpy(req->tz, tz, sizeof(req->tz));
    if (xTaskCreate(tz_apply_task, "th_tz", 3072, req, 3, NULL) != pdPASS) {
        free(req);
        ui_toast("设置失败：无法创建任务");
        return;
    }
    ui_toast("时区已设为 %s", tz);
}

static void sync_ntp_cb(lv_event_t *e)
{
    (void)e;
    const esp_err_t err = calendar_sync_ntp_async();
    if (err == ESP_ERR_TIMEOUT) {
        ui_toast("正在校时，请稍候…");
    } else if (err != ESP_OK) {
        ui_toast("校时失败：%s", esp_err_to_name(err));
    } else {
        ui_toast("正在校时…");
    }
}

static esp_err_t settings_on_sync_result(int32_t event_id, void *data)
{
    (void)event_id;
    const esp_err_t err = (data != NULL) ? *(const esp_err_t *)data : ESP_FAIL;
    ui_toast(err == ESP_OK ? "校时成功" : "校时失败：%s", esp_err_to_name(err));
    refresh_time_card();
    return ESP_OK;
}

static void city_clicked_cb(lv_event_t *e)
{
    (void)e;
    ui_toast("当前城市：%s", weather_get_city()[0] ? weather_get_city() : "未设置");
}

typedef struct {
    uint32_t count;
} word_count_request_t;

static uint32_t s_word_daily = CONFIG_TODOHELPER_WORD_DAILY_COUNT;
static volatile bool s_word_daily_pending;

static void word_count_apply_task(void *arg)
{
    word_count_request_t *req = (word_count_request_t *)arg;
    const esp_err_t err = word_set_daily_count(req->count);
    free(req);
    if (err != ESP_OK) {
        SYS_LOGW(TAG, "daily word count save failed: %s", esp_err_to_name(err));
    }
    s_word_daily_pending = false;
    (void)ui_run_async(settings_refresh_async, NULL);
    vTaskDelete(NULL);
}

static void word_count_apply(uint32_t count)
{
    s_word_daily_pending = true;
    word_count_request_t *req = calloc(1, sizeof(*req));
    if (req == NULL) {
        (void)word_set_daily_count(count);
        s_word_daily_pending = false;
        return;
    }
    req->count = count;
    if (xTaskCreate(word_count_apply_task, "th_word_n", 3072, req, 3, NULL) != pdPASS) {
        free(req);
        (void)word_set_daily_count(count);
        s_word_daily_pending = false;
    }
}

static void word_count_up_cb(lv_event_t *e)
{
    (void)e;
    uint32_t count = s_word_daily + 5;
    if (count > 100) count = 100;
    s_word_daily = count;
    word_count_apply(count);
    ui_toast("每日单词数：%u", (unsigned)count);
}

static void word_count_down_cb(lv_event_t *e)
{
    (void)e;
    uint32_t count = (s_word_daily > 5) ? (s_word_daily - 5) : 1;
    s_word_daily = count;
    word_count_apply(count);
    ui_toast("每日单词数：%u", (unsigned)count);
}

static void word_reset_cb(lv_event_t *e)
{
    (void)e;
    (void)word_reset_progress();
    ui_toast("单词进度已清空");
    refresh_word_card();
}

static void word_book_cycle_done_async(void *arg)
{
    char *msg = (char *)arg;
    refresh_word_card();
    if (msg != NULL) {
        ui_toast("%s", msg);
        free(msg);
    }
}

static void word_book_cycle_worker(void *arg)
{
    (void)arg;
    word_book_info_t *books = calloc(16, sizeof(word_book_info_t));
    size_t count = 0;
    char *toast_msg = malloc(128);
    if (books != NULL && word_list_books(books, 16, &count) == ESP_OK && count > 1) {
        const char *cur = word_get_book();
        size_t cur_i = 0;
        for (size_t i = 0; i < count; i++) {
            if (strcmp(books[i].name, cur) == 0) {
                cur_i = i;
                break;
            }
        }
        const size_t next_i = (cur_i + 1) % count;
        (void)word_set_book(books[next_i].name);
        if (toast_msg != NULL) {
            snprintf(toast_msg, 128, "已切换词书：%s", books[next_i].title);
        }
    } else if (toast_msg != NULL) {
        snprintf(toast_msg, 128, "请在手机 App 或网页端上传更多词书");
    }
    free(books);
    (void)ui_run_async(word_book_cycle_done_async, toast_msg);
    vTaskDelete(NULL);
}

static void word_book_cycle_cb(lv_event_t *e)
{
    (void)e;
    if (xTaskCreate(word_book_cycle_worker, "th_book_sw", 4096, NULL, 3, NULL) != pdPASS) {
        ui_toast("切换失败：内存不足");
    }
}

/* ------------------------------------------------------------------------ */
/* Security & Reboot actions                                                 */
/* ------------------------------------------------------------------------ */

typedef struct {
    char token[64];
} auth_request_t;

static void auth_apply_task(void *arg)
{
    auth_request_t *req = (auth_request_t *)arg;
    const char *tok = (req != NULL && req->token[0] != '\0') ? req->token : NULL;
    const esp_err_t err = sync_server_set_auth_token(tok);
    if (err != ESP_OK) {
        SYS_LOGW(TAG, "updating HTTP auth failed: %s", esp_err_to_name(err));
    }
    free(req);
    (void)ui_run_async(settings_refresh_async, NULL);
    vTaskDelete(NULL);
}

static void auth_enable_cb(lv_event_t *e)
{
    (void)e;
    char token[33];
    for (int i = 0; i < 32; i++) {
        token[i] = "0123456789abcdef"[(esp_random() >> (i % 8)) & 0x0F];
    }
    token[32] = '\0';

    auth_request_t *req = calloc(1, sizeof(*req));
    bool queued = false;
    if (req != NULL) {
        strlcpy(req->token, token, sizeof(req->token));
        queued = (xTaskCreate(auth_apply_task, "th_auth", 3072, req, 3, NULL) == pdPASS);
        if (!queued) {
            free(req);
        }
    }
    esp_err_t err = ESP_OK;
    if (!queued) {
        err = sync_server_set_auth_token(token);
    }

    if (err == ESP_OK) {
        ui_dialog_secret("HTTP 鉴权已开启",
                         "把下面的 token 填进网页控制台或 App 的「访问令牌」。",
                         token,
                         "请妥善保存；如需更换随时可在这里重新生成。",
                         "知道了");
        SYS_LOGI(TAG, "HTTP auth token rotated");
    } else {
        ui_toast("开启失败：%s", esp_err_to_name(err));
    }
    refresh_security_card();
}

static void auth_disable_cb(lv_event_t *e)
{
    (void)e;
    auth_request_t *req = calloc(1, sizeof(*req));
    if (req != NULL &&
        xTaskCreate(auth_apply_task, "th_auth", 3072, req, 3, NULL) == pdPASS) {
        ui_toast("HTTP 鉴权已关闭");
        return;
    }
    free(req);
    (void)sync_server_set_auth_token(NULL);
    ui_toast("HTTP 鉴权已关闭");
    refresh_security_card();
}

static void reboot_tick(lv_timer_t *timer)
{
    (void)timer;
    esp_restart();
}

static void reboot_confirm_cb(lv_event_t *e)
{
    lv_obj_t *mbox = (lv_obj_t *)lv_event_get_user_data(e);
    ui_toast("重启中…");
    lv_timer_t *timer = lv_timer_create(reboot_tick, 300, NULL);
    if (timer != NULL) {
        lv_timer_set_repeat_count(timer, 1);
    } else {
        esp_restart();
    }
    if (mbox != NULL) {
        lv_msgbox_close(mbox);
    }
}

static void reboot_cb(lv_event_t *e)
{
    (void)e;
    lv_obj_t *mbox = ui_dialog_confirm("重启设备",
                                       "确认立即重启 ToDoHelper？",
                                       "重启", "取消",
                                       reboot_confirm_cb, NULL);
    if (mbox == NULL) {
        ui_toast("无法打开确认框");
    }
}

/* ------------------------------------------------------------------------ */
/* Card refreshers (dirty-checked, no-op when card not built)                */
/* ------------------------------------------------------------------------ */

static void ai_prompt_summary(const char *prompt, char *out, size_t out_size)
{
    const char *p = (prompt != NULL) ? prompt : "";
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') {
        p++;
    }
    if (p[0] == '\0') {
        snprintf(out, out_size, "%s", "");
        return;
    }
    size_t n = strlen(p);
    bool truncated = false;
    if (n > 120) {
        n = 120;
        truncated = true;
        size_t pos = n;
        while (pos > 0 && (((unsigned char)p[pos - 1] & 0xC0u) == 0x80u)) {
            pos--;
        }
        if (pos > 0) {
            const unsigned char lead = (unsigned char)p[pos - 1];
            size_t expected = 1;
            if ((lead & 0x80u) == 0x00u) {
                expected = 1;
            } else if ((lead & 0xE0u) == 0xC0u) {
                expected = 2;
            } else if ((lead & 0xF0u) == 0xE0u) {
                expected = 3;
            } else if ((lead & 0xF8u) == 0xF0u) {
                expected = 4;
            }
            if (n - (pos - 1) < expected) {
                n = pos - 1;
            }
        }
    }
    size_t end = n;
    for (size_t i = 0; i < n; i++) {
        if (p[i] == '!' || p[i] == '?') {
            end = i + 1;
            truncated = false;
            break;
        }
        if (i + 2 < n && (unsigned char)p[i] == 0xE3u &&
            (unsigned char)p[i + 1] == 0x80u && (unsigned char)p[i + 2] == 0x82u) {
            end = i + 3;
            truncated = false;
            break;
        }
    }
    snprintf(out, out_size, "%.*s%s", (int)end, p, truncated ? "…" : "");
}

static void refresh_ai_card(void)
{
    if (s_wake_btn != NULL) {
        const int wake_on = (voice_service_get_wake_mode() == VOICE_WAKE_KEYWORD) ? 1 : 0;
        if (s_wake_btn_state != wake_on) {
            s_wake_btn_state = wake_on;
            lv_obj_t *l = lv_obj_get_child(s_wake_btn, 0);
            if (l != NULL) {
                lv_label_set_text(l, wake_on ? "唤醒词「你好小智」：开"
                                             : "唤醒词「你好小智」：关");
            }
            set_button_color(s_wake_btn, wake_on ? UI_COLOR_PRIMARY : UI_COLOR_SURFACE_ALT);
        }
    }

    if (s_ai_key_label == NULL) {
        return;
    }

    const bool has_key = ai_service_has_api_key();
    const char *key_text = has_key ? "已配置" : "未配置";
    if (strcmp(key_text, s_ai_key_text) != 0) {
        strlcpy(s_ai_key_text, key_text, sizeof(s_ai_key_text));
        lv_label_set_text(s_ai_key_label, s_ai_key_text);
        lv_obj_set_style_text_color(s_ai_key_label,
                                    has_key ? UI_COLOR_SUCCESS : UI_COLOR_WARNING, 0);
    }

    if (s_ai_hint_label != NULL) {
        const bool hidden = has_key;
        if (lv_obj_has_flag(s_ai_hint_label, LV_OBJ_FLAG_HIDDEN) != hidden) {
            if (hidden) {
                lv_obj_add_flag(s_ai_hint_label, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_remove_flag(s_ai_hint_label, LV_OBJ_FLAG_HIDDEN);
            }
        }
    }

    const char *model = ai_service_get_model();
    if (strcmp(model, s_ai_model_text) != 0) {
        strlcpy(s_ai_model_text, model, sizeof(s_ai_model_text));
        for (int i = 0; i < 2; i++) {
            const bool active = (strcmp(model, s_ai_models[i]) == 0);
            set_button_color(s_ai_model_btn[i],
                             active ? UI_COLOR_PRIMARY : UI_COLOR_SURFACE_ALT);
        }
    }
    const bool known_model = (strcmp(model, s_ai_models[0]) == 0) ||
                             (strcmp(model, s_ai_models[1]) == 0);
    if (s_ai_model_label != NULL) {
        if (known_model) {
            if (!lv_obj_has_flag(s_ai_model_label, LV_OBJ_FLAG_HIDDEN)) {
                lv_obj_add_flag(s_ai_model_label, LV_OBJ_FLAG_HIDDEN);
            }
        } else {
            char text[48];
            snprintf(text, sizeof(text), "当前模型：%s", model);
            label_set_cached(s_ai_model_label, s_ai_model_name_text,
                             sizeof(s_ai_model_name_text), text);
            if (lv_obj_has_flag(s_ai_model_label, LV_OBJ_FLAG_HIDDEN)) {
                lv_obj_remove_flag(s_ai_model_label, LV_OBJ_FLAG_HIDDEN);
            }
        }
    }

    char rounds[16];
    snprintf(rounds, sizeof(rounds), "%u", (unsigned)ai_service_get_history_rounds());
    label_set_cached(s_ai_rounds_label, s_ai_rounds_text, sizeof(s_ai_rounds_text), rounds);

    if (s_ai_prompt_label != NULL) {
        char summary[160];
        char text[224];
        ai_prompt_summary(ai_service_get_system_prompt(), summary, sizeof(summary));
        snprintf(text, sizeof(text), "%s（可在网页端修改）", summary);
        label_set_cached(s_ai_prompt_label, s_ai_prompt_text, sizeof(s_ai_prompt_text), text);
    }
}

static void refresh_time_card(void)
{
    if (s_tz_state_label == NULL) {
        return;
    }
    char tz_state[64];
    snprintf(tz_state, sizeof(tz_state), "%s · %s", calendar_get_timezone(),
             calendar_time_synced() ? "已同步" : "未同步");
    label_set_cached(s_tz_state_label, s_tz_state_text, sizeof(s_tz_state_text), tz_state);
}

static void refresh_word_card(void)
{
    if (s_word_book_label == NULL) {
        return;
    }
    if (!s_word_daily_pending) {
        uint32_t daily = word_get_daily_count();
        if (daily < 1u) daily = 1u;
        if (daily > 100u) daily = 100u;
        s_word_daily = daily;
    }

    label_set_cached(s_word_book_label, s_word_book_text, sizeof(s_word_book_text),
                     word_get_book_title());
    set_button_text(s_word_cloud_btn, s_word_cloud_text, sizeof(s_word_cloud_text),
                    "切换下一本词书");

    word_stats_t stats;
    char text[96];
    if (word_stats(&stats) == ESP_OK) {
        snprintf(text, sizeof(text), "共 %u 词 · 掌握 %u · 生词本 %u · 每日新词 %u",
                 (unsigned)stats.total, (unsigned)stats.learned,
                 (unsigned)stats.notebook_count, (unsigned)word_get_daily_count());
    } else {
        snprintf(text, sizeof(text), "词库载入中…");
    }
    label_set_cached(s_word_stats_label, s_word_stats_text, sizeof(s_word_stats_text), text);
}

static void format_server_url(char *out, size_t out_size)
{
    char ip_url[40];
    sync_server_ip_url(ip_url, sizeof(ip_url));
    const char *primary = sync_server_url();
    if (strstr(primary, ".local") != NULL && strncmp(ip_url, "http", 4) == 0) {
        snprintf(out, out_size, "%s\n或 %s", ip_url, primary);
    } else {
        snprintf(out, out_size, "%s", primary);
    }
}

static void refresh_security_card(void)
{
    if (s_url_label == NULL && s_auth_label == NULL && s_relay_label == NULL) {
        return;
    }
    char url[128];
    format_server_url(url, sizeof(url));
    label_set_cached(s_url_label, s_url_text, sizeof(s_url_text), url);

    if (s_auth_label != NULL) {
        char auth[96];
        snprintf(auth, sizeof(auth), "鉴权：%s · 浏览器打开上方地址访问控制台",
                 sync_server_auth_required() ? "已开启（网页需填 token）" : "未开启");
        label_set_cached(s_auth_label, s_auth_text, sizeof(s_auth_text), auth);
    }

    if (s_relay_label != NULL) {
        char rurl[96] = { 0 };
        (void)sys_config_get_str(SYS_KEY_RELAY_URL, rurl, sizeof(rurl));
        const bool cfg = cloud_relay_is_configured();
        const bool conn = cloud_relay_is_connected();
        char relay_buf[160];
        if (!cfg) {
            snprintf(relay_buf, sizeof(relay_buf),
                     "公网中继：未配置（可在网页或 App 设置 wss:// 地址与密钥）");
        } else {
            snprintf(relay_buf, sizeof(relay_buf), "公网中继：%s · %s",
                     conn ? "已连接" : "重连中", rurl[0] ? rurl : "(已配置)");
        }
        label_set_cached(s_relay_label, s_relay_text, sizeof(s_relay_text), relay_buf);
        lv_obj_set_style_text_color(s_relay_label,
                                    conn ? UI_COLOR_SUCCESS : UI_COLOR_TEXT_MUTED, 0);
    }
}

static void refresh_device_card(void)
{
    if (s_info_value[0] == NULL) {
        return;
    }

    char ip[16] = { 0 };
    char mac[18] = { 0 };
    (void)wifi_manager_get_ip(ip, sizeof(ip));
    (void)wifi_manager_get_mac(mac, sizeof(mac));
    const esp_app_desc_t *app = esp_app_get_description();

    char text[80];
    snprintf(text, sizeof(text), "%s", (app != NULL) ? app->version : "?");
    label_set_cached(s_info_value[0], s_info_cache[0], sizeof(s_info_cache[0]), text);

    snprintf(text, sizeof(text), "%s", (app != NULL) ? app->idf_ver : "?");
    label_set_cached(s_info_value[1], s_info_cache[1], sizeof(s_info_cache[1]), text);

    snprintf(text, sizeof(text), "%s", ip[0] ? ip : "未连接");
    label_set_cached(s_info_value[2], s_info_cache[2], sizeof(s_info_cache[2]), text);

    snprintf(text, sizeof(text), "%s", mac[0] ? mac : "-");
    label_set_cached(s_info_value[3], s_info_cache[3], sizeof(s_info_cache[3]), text);

    snprintf(text, sizeof(text), "%s · 剩余 %llu KB",
             storage_sd_available() ? "SD 卡" : "内置",
             (unsigned long long)(storage_free_bytes() / 1024));
    label_set_cached(s_info_value[4], s_info_cache[4], sizeof(s_info_cache[4]), text);

    snprintf(text, sizeof(text), "%s", calendar_get_timezone());
    label_set_cached(s_info_value[5], s_info_cache[5], sizeof(s_info_cache[5]), text);

    snprintf(text, sizeof(text), "%s · %s", weather_get_provider(),
             weather_get_city()[0] ? weather_get_city() : "未设置");
    label_set_cached(s_info_value[6], s_info_cache[6], sizeof(s_info_cache[6]), text);

    char url[128];
    format_server_url(url, sizeof(url));
    label_set_cached(s_info_value[7], s_info_cache[7], sizeof(s_info_cache[7]), url);
}

/* ------------------------------------------------------------------------ */
/* Dynamic tab content lifecycle                                             */
/* ------------------------------------------------------------------------ */

static void settings_state_reset(void)
{
    s_never_sleep_btn = NULL;
    s_idle_timeout_slider = NULL;
    s_idle_timeout_val = NULL;
    s_night_toggle_btn = NULL;
    s_night_brt_btn = NULL;
    s_night_start_btn = NULL;
    s_night_end_btn = NULL;
    s_idle_style_btn = NULL;
    s_idle_theme_btn = NULL;
    s_idle_info_btn = NULL;
    s_idle_mood_btn = NULL;
    s_idle_touch_btn = NULL;
    s_idle_voice_btn = NULL;
    s_idle_hide_time_btn = NULL;
    s_sched_wknd_btn = NULL;
    s_show_telem_btn = NULL;
    s_clk_sec_btn = NULL;

    s_wake_btn = NULL;
    s_wake_btn_state = -1;
    s_ai_key_label = NULL;
    s_ai_hint_label = NULL;
    s_ai_model_btn[0] = NULL;
    s_ai_model_btn[1] = NULL;
    s_ai_model_label = NULL;
    s_ai_rounds_label = NULL;
    s_ai_prompt_label = NULL;

    s_tz_state_label = NULL;
    s_word_book_label = NULL;
    s_word_cloud_btn = NULL;
    s_word_stats_label = NULL;

    s_auth_label = NULL;
    s_url_label = NULL;
    s_relay_label = NULL;

    for (int i = 0; i < INFO_ROW_COUNT; i++) {
        s_info_value[i] = NULL;
    }

    s_slider_count = 0;
    for (size_t i = 0; i < SETTINGS_MAX_SLIDERS; i++) {
        s_slider_objs[i] = NULL;
        s_slider_values[i] = NULL;
    }

    memset(s_ai_key_text, 0, sizeof(s_ai_key_text));
    memset(s_ai_model_text, 0, sizeof(s_ai_model_text));
    memset(s_ai_model_name_text, 0, sizeof(s_ai_model_name_text));
    memset(s_ai_rounds_text, 0, sizeof(s_ai_rounds_text));
    memset(s_ai_prompt_text, 0, sizeof(s_ai_prompt_text));
    memset(s_word_book_text, 0, sizeof(s_word_book_text));
    memset(s_word_cloud_text, 0, sizeof(s_word_cloud_text));
    memset(s_word_stats_text, 0, sizeof(s_word_stats_text));
    memset(s_tz_state_text, 0, sizeof(s_tz_state_text));
    memset(s_info_cache, 0, sizeof(s_info_cache));
    memset(s_url_text, 0, sizeof(s_url_text));
    memset(s_auth_text, 0, sizeof(s_auth_text));
    memset(s_relay_text, 0, sizeof(s_relay_text));
}

static void settings_content_destroy(void)
{
    if (s_detail_pane != NULL) {
        lv_obj_clean(s_detail_pane);
    }
    settings_state_reset();
    s_content_built = false;
}

static void idle_cfg_buttons_sync(void);

typedef enum {
    IDLE_CFG_STYLE = 0,
    IDLE_CFG_THEME,
    IDLE_CFG_INFO,
    IDLE_CFG_MOOD,
    IDLE_CFG_TOUCH,
    IDLE_CFG_VOICE,
    IDLE_CFG_HIDE_TIME,
} idle_cfg_field_t;

typedef struct {
    idle_cfg_field_t field;
    int32_t i32_val;
    bool bool_val;
} idle_cfg_req_t;

static volatile bool s_idle_cfg_pending;
static int32_t s_idle_style_cache;
static int32_t s_idle_theme_cache;
static int32_t s_idle_info_cache = 1;
static int32_t s_idle_mood_cache = 1;
static bool s_idle_touch_cache = true;
static bool s_idle_voice_cache = true;
static bool s_idle_hide_time_cache = false;

static void idle_cfg_done_async(void *arg)
{
    (void)arg;
    s_idle_cfg_pending = false;
    idle_face_reload_config();
    idle_cfg_buttons_sync();
}

static void idle_cfg_write_task(void *arg)
{
    idle_cfg_req_t *req = (idle_cfg_req_t *)arg;
    if (req != NULL) {
        switch (req->field) {
        case IDLE_CFG_STYLE:
            (void)sys_config_set_i32(SYS_KEY_IDLE_STYLE, req->i32_val);
            break;
        case IDLE_CFG_THEME:
            (void)sys_config_set_i32(SYS_KEY_IDLE_THEME, req->i32_val);
            break;
        case IDLE_CFG_INFO:
            (void)sys_config_set_i32(SYS_KEY_IDLE_INFO, req->i32_val);
            break;
        case IDLE_CFG_MOOD:
            (void)sys_config_set_i32(SYS_KEY_IDLE_MOOD, req->i32_val);
            break;
        case IDLE_CFG_TOUCH:
            (void)sys_config_set_bool(SYS_KEY_IDLE_TOUCH, req->bool_val);
            break;
        case IDLE_CFG_VOICE:
            (void)sys_config_set_bool(SYS_KEY_IDLE_VOICE, req->bool_val);
            break;
        case IDLE_CFG_HIDE_TIME:
            (void)sys_config_set_bool(SYS_KEY_IDLE_HIDE_TIME, req->bool_val);
            break;
        }
        free(req);
    }
    (void)ui_run_async(idle_cfg_done_async, NULL);
    vTaskDelete(NULL);
}

static void idle_cfg_submit(idle_cfg_field_t field, int32_t i32_val, bool bool_val)
{
    if (s_idle_cfg_pending) {
        return;
    }
    s_idle_cfg_pending = true;
    idle_cfg_req_t *req = calloc(1, sizeof(*req));
    if (req == NULL) {
        s_idle_cfg_pending = false;
        ui_toast("设置失败：内存不足");
        return;
    }
    req->field = field;
    req->i32_val = i32_val;
    req->bool_val = bool_val;
    if (xTaskCreate(idle_cfg_write_task, "th_icfg", 3072, req, 3, NULL) != pdPASS) {
        s_idle_cfg_pending = false;
        free(req);
        ui_toast("设置失败：无法创建任务");
    }
}

static void idle_cfg_buttons_sync(void)
{
    if (!s_idle_cfg_pending) {
        s_idle_style_cache = sys_config_get_i32_or(SYS_KEY_IDLE_STYLE, 0);
        s_idle_theme_cache = sys_config_get_i32_or(SYS_KEY_IDLE_THEME, 0);
        s_idle_info_cache = sys_config_get_i32_or(SYS_KEY_IDLE_INFO, 1);
        s_idle_mood_cache = sys_config_get_i32_or(SYS_KEY_IDLE_MOOD, 1);
        s_idle_touch_cache = sys_config_get_bool_or(SYS_KEY_IDLE_TOUCH, true);
        s_idle_voice_cache = sys_config_get_bool_or(SYS_KEY_IDLE_VOICE, true);
        s_idle_hide_time_cache = sys_config_get_bool_or(SYS_KEY_IDLE_HIDE_TIME, false);
    }

    static const char *const k_styles[] = { "经典线框", "胶囊眼", "像素风", "猫眼" };
    static const char *const k_themes[] = { "纯白", "冰蓝", "暖琥珀", "薄荷绿", "智能随动" };
    static const char *const k_infos[] = { "纯净眼睛", "时钟专注", "极简仪表" };
    static const char *const k_moods[] = { "安静", "灵动", "整活" };

    if (s_idle_style_btn != NULL) {
        lv_obj_t *l = lv_obj_get_child(s_idle_style_btn, 0);
        if (l) lv_label_set_text_fmt(l, "眼型：%s", k_styles[s_idle_style_cache & 3]);
    }
    if (s_idle_theme_btn != NULL) {
        lv_obj_t *l = lv_obj_get_child(s_idle_theme_btn, 0);
        const int32_t t = (s_idle_theme_cache >= 0 && s_idle_theme_cache <= 4) ? s_idle_theme_cache : 0;
        if (l) lv_label_set_text_fmt(l, "配色：%s", k_themes[t]);
    }
    if (s_idle_info_btn != NULL) {
        lv_obj_t *l = lv_obj_get_child(s_idle_info_btn, 0);
        const int32_t inf = (s_idle_info_cache >= 0 && s_idle_info_cache <= 2) ? s_idle_info_cache : 1;
        if (l) lv_label_set_text_fmt(l, "待机信息：%s", k_infos[inf]);
    }
    if (s_idle_mood_btn != NULL) {
        lv_obj_t *l = lv_obj_get_child(s_idle_mood_btn, 0);
        const int32_t m = (s_idle_mood_cache >= 0 && s_idle_mood_cache <= 2) ? s_idle_mood_cache : 1;
        if (l) lv_label_set_text_fmt(l, "性格：%s", k_moods[m]);
    }
    if (s_idle_touch_btn != NULL) {
        lv_obj_t *l = lv_obj_get_child(s_idle_touch_btn, 0);
        if (l) lv_label_set_text(l, s_idle_touch_cache ? "触控互动：开" : "触控互动：关");
        set_button_color(s_idle_touch_btn, s_idle_touch_cache ? UI_COLOR_PRIMARY : UI_COLOR_SURFACE_ALT);
    }
    if (s_idle_voice_btn != NULL) {
        lv_obj_t *l = lv_obj_get_child(s_idle_voice_btn, 0);
        if (l) lv_label_set_text(l, s_idle_voice_cache ? "原位语音：开" : "原位语音：关");
        set_button_color(s_idle_voice_btn, s_idle_voice_cache ? UI_COLOR_PRIMARY : UI_COLOR_SURFACE_ALT);
    }
    if (s_idle_hide_time_btn != NULL) {
        lv_obj_t *l = lv_obj_get_child(s_idle_hide_time_btn, 0);
        if (l) lv_label_set_text(l, s_idle_hide_time_cache ? "隐藏时间：开" : "隐藏时间：关");
        set_button_color(s_idle_hide_time_btn, s_idle_hide_time_cache ? UI_COLOR_PRIMARY : UI_COLOR_SURFACE_ALT);
    }
}

static void idle_style_cycle_cb(lv_event_t *e)
{
    (void)e;
    s_idle_style_cache = (s_idle_style_cache + 1) % 4;
    idle_cfg_buttons_sync();
    idle_cfg_submit(IDLE_CFG_STYLE, s_idle_style_cache, false);
}

static void idle_theme_cycle_cb(lv_event_t *e)
{
    (void)e;
    s_idle_theme_cache = (s_idle_theme_cache + 1) % 5;
    idle_cfg_buttons_sync();
    idle_cfg_submit(IDLE_CFG_THEME, s_idle_theme_cache, false);
}

static void idle_info_cycle_cb(lv_event_t *e)
{
    (void)e;
    s_idle_info_cache = (s_idle_info_cache + 1) % 3;
    idle_cfg_buttons_sync();
    idle_cfg_submit(IDLE_CFG_INFO, s_idle_info_cache, false);
}

static void idle_mood_cycle_cb(lv_event_t *e)
{
    (void)e;
    s_idle_mood_cache = (s_idle_mood_cache + 1) % 3;
    idle_cfg_buttons_sync();
    idle_cfg_submit(IDLE_CFG_MOOD, s_idle_mood_cache, false);
}

static void idle_touch_toggle_cb(lv_event_t *e)
{
    (void)e;
    s_idle_touch_cache = !s_idle_touch_cache;
    idle_cfg_buttons_sync();
    idle_cfg_submit(IDLE_CFG_TOUCH, 0, s_idle_touch_cache);
}

static void idle_voice_toggle_cb(lv_event_t *e)
{
    (void)e;
    s_idle_voice_cache = !s_idle_voice_cache;
    idle_cfg_buttons_sync();
    idle_cfg_submit(IDLE_CFG_VOICE, 0, s_idle_voice_cache);
}

static void idle_hide_time_toggle_cb(lv_event_t *e)
{
    (void)e;
    s_idle_hide_time_cache = !s_idle_hide_time_cache;
    idle_cfg_buttons_sync();
    idle_cfg_submit(IDLE_CFG_HIDE_TIME, 0, s_idle_hide_time_cache);
    ui_toast(s_idle_hide_time_cache ? "已隐藏待机时间" : "已显示待机时间");
}

static void preview_idle_cb(lv_event_t *e)
{
    (void)e;
    (void)sys_events_post(SYS_EVENT_IDLE_TIMEOUT, NULL, 0);
}

static void build_tab_display(lv_obj_t *pane)
{
    lv_obj_t *display = NULL;
    if (add_card(pane, "显示与待机", &display) == NULL) {
        return;
    }

    s_brightness.value = s_pending.brightness;
    s_idle_bright.value = s_pending.idle_brightness;
    s_idle_timeout.value = (s_pending.idle_timeout > 0)
                               ? s_pending.idle_timeout
                               : s_last_idle_timeout;

    setting_slider_t *defs[] = { &s_brightness, &s_idle_bright, &s_idle_timeout };
    s_slider_count = 0;
    for (size_t i = 0; i < sizeof(defs) / sizeof(defs[0]) && s_slider_count < SETTINGS_MAX_SLIDERS;
         i++) {
        lv_obj_t *row = add_slider(display, defs[i]);
        if (row == NULL) {
            break;
        }
        lv_obj_t *slider = lv_obj_get_child(row, 1);
        lv_obj_t *val_label = (slider != NULL) ? lv_obj_get_user_data(slider) : NULL;
        s_slider_objs[s_slider_count] = slider;
        s_slider_values[s_slider_count] = val_label;
        if (defs[i] == &s_idle_timeout) {
            s_idle_timeout_slider = slider;
            s_idle_timeout_val = val_label;
        }
        s_slider_count++;
    }

    lv_obj_t *never_sleep_row = add_row(display);
    s_never_sleep_btn = add_button(never_sleep_row, "永不休眠：关", never_sleep_toggle_cb,
                                   NULL, UI_COLOR_SURFACE_ALT);
    never_sleep_ui_sync();

    lv_obj_t *night_row = add_row(display);
    s_night_toggle_btn = add_button(night_row, "夜间护眼 23-07：关", night_toggle_cb,
                                    NULL, UI_COLOR_SURFACE_ALT);
    s_night_brt_btn = add_button(night_row, "夜间亮度：20%", night_brt_cycle_cb,
                                 NULL, UI_COLOR_SURFACE_ALT);

    lv_obj_t *night_time_row = add_row(display);
    s_night_start_btn = add_button(night_time_row, "护眼开始：23:00", night_start_cycle_cb,
                                   NULL, UI_COLOR_SURFACE_ALT);
    s_night_end_btn = add_button(night_time_row, "护眼结束：07:00", night_end_cycle_cb,
                                 NULL, UI_COLOR_SURFACE_ALT);
    night_buttons_sync();

    lv_obj_t *idle_row1 = add_row(display);
    s_idle_style_btn = add_button(idle_row1, "眼型：经典线框", idle_style_cycle_cb,
                                  NULL, UI_COLOR_SURFACE_ALT);
    s_idle_theme_btn = add_button(idle_row1, "配色：纯白", idle_theme_cycle_cb,
                                  NULL, UI_COLOR_SURFACE_ALT);

    lv_obj_t *idle_row2 = add_row(display);
    s_idle_info_btn = add_button(idle_row2, "待机信息：时钟专注", idle_info_cycle_cb,
                                 NULL, UI_COLOR_SURFACE_ALT);
    s_idle_mood_btn = add_button(idle_row2, "性格：灵动", idle_mood_cycle_cb,
                                 NULL, UI_COLOR_SURFACE_ALT);

    lv_obj_t *idle_row3 = add_row(display);
    s_idle_touch_btn = add_button(idle_row3, "触控互动：开", idle_touch_toggle_cb,
                                  NULL, UI_COLOR_SURFACE_ALT);
    s_idle_voice_btn = add_button(idle_row3, "原位语音：开", idle_voice_toggle_cb,
                                  NULL, UI_COLOR_SURFACE_ALT);

    lv_obj_t *preview_row = add_row(display);
    s_idle_hide_time_btn = add_button(preview_row, "隐藏时间：关", idle_hide_time_toggle_cb,
                                      NULL, UI_COLOR_SURFACE_ALT);
    (void)add_button(preview_row, "预览待机界面", preview_idle_cb,
                     NULL, UI_COLOR_SURFACE_ALT);
    idle_cfg_buttons_sync();

    lv_obj_t *sched_row = add_row(display);
    s_sched_wknd_cache = schedule_get_show_weekend();
    s_sched_wknd_btn = add_button(sched_row, "课表周末：隐藏 (5天)", sched_wknd_toggle_cb,
                                  NULL, UI_COLOR_SURFACE_ALT);
    sched_wknd_btn_sync();

    lv_obj_t *sb_row = add_row(display);
    s_show_telem_cache = sys_config_get_bool_or(SYS_KEY_SHOW_TELEMETRY, false);
    s_clk_sec_cache = sys_config_get_bool_or(SYS_KEY_CLOCK_SECONDS, false);
    s_show_telem_btn = add_button(sb_row, "状态栏遥测：关", show_telem_toggle_cb,
                                  NULL, UI_COLOR_SURFACE_ALT);
    s_clk_sec_btn = add_button(sb_row, "时钟显示秒：关", clk_sec_toggle_cb,
                               NULL, UI_COLOR_SURFACE_ALT);
    statusbar_prefs_btn_sync();
}

static void build_tab_ai_voice(lv_obj_t *pane)
{
    /* Voice wake-word card (memory-saving toggle) */
    lv_obj_t *voice_body = NULL;
    if (add_card(pane, "语音唤醒", &voice_body) != NULL) {
        lv_obj_t *wake_row = add_row(voice_body);
        s_wake_btn = add_button(wake_row, "唤醒词「你好小智」：关", wake_toggle_cb,
                                NULL, UI_COLOR_SURFACE_ALT);
        lv_obj_t *wake_hint = lv_label_create(voice_body);
        lv_obj_set_width(wake_hint, LV_PCT(100));
        lv_label_set_long_mode(wake_hint, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_style_text_font(wake_hint, ui_font(UI_FONT_SMALL), 0);
        lv_obj_set_style_text_color(wake_hint, UI_COLOR_TEXT_MUTED, 0);
        lv_label_set_text(wake_hint, "开启后离线监听「你好小智」；关闭可释放约 24 KB 内部内存");
    }

    /* AI chat card */
    lv_obj_t *ai_body = NULL;
    if (add_card(pane, "AI 对话", &ai_body) == NULL) {
        return;
    }

    lv_obj_t *key_row = add_row(ai_body);
    lv_obj_t *key_name = lv_label_create(key_row);
    lv_label_set_text(key_name, "API Key");
    lv_obj_set_style_text_font(key_name, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(key_name, UI_COLOR_TEXT, 0);

    s_ai_key_label = lv_label_create(key_row);
    lv_obj_set_flex_grow(s_ai_key_label, 1);
    lv_obj_set_style_text_align(s_ai_key_label, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_font(s_ai_key_label, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(s_ai_key_label, UI_COLOR_WARNING, 0);

    s_ai_hint_label = lv_label_create(ai_body);
    lv_obj_set_width(s_ai_hint_label, LV_PCT(100));
    lv_label_set_long_mode(s_ai_hint_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(s_ai_hint_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_ai_hint_label, UI_COLOR_TEXT_MUTED, 0);
    lv_label_set_text(s_ai_hint_label, "本机没有键盘，请在网页端配置");

    lv_obj_t *model_row = add_row(ai_body);
    for (int i = 0; i < 2; i++) {
        s_ai_model_btn[i] = add_button(model_row, s_ai_models[i], ai_model_clicked_cb,
                                       s_ai_models[i], UI_COLOR_SURFACE_ALT);
    }

    s_ai_model_label = lv_label_create(ai_body);
    lv_obj_set_width(s_ai_model_label, LV_PCT(100));
    lv_obj_set_style_text_font(s_ai_model_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_ai_model_label, UI_COLOR_TEXT_MUTED, 0);
    lv_obj_add_flag(s_ai_model_label, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *rounds_row = add_row(ai_body);
    lv_obj_t *rounds_name = lv_label_create(rounds_row);
    lv_label_set_text(rounds_name, "保留轮数");
    lv_obj_set_style_text_font(rounds_name, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(rounds_name, UI_COLOR_TEXT, 0);

    lv_obj_t *minus = add_button(rounds_row, "-", ai_rounds_clicked_cb,
                                 (void *)(intptr_t)-1, UI_COLOR_SURFACE_ALT);
    lv_obj_set_flex_grow(minus, 0);
    lv_obj_set_width(minus, 56);

    s_ai_rounds_label = lv_label_create(rounds_row);
    lv_obj_set_flex_grow(s_ai_rounds_label, 1);
    lv_obj_set_style_text_align(s_ai_rounds_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_ai_rounds_label, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(s_ai_rounds_label, UI_COLOR_PRIMARY, 0);

    lv_obj_t *plus = add_button(rounds_row, "+", ai_rounds_clicked_cb,
                                (void *)(intptr_t)1, UI_COLOR_SURFACE_ALT);
    lv_obj_set_flex_grow(plus, 0);
    lv_obj_set_width(plus, 56);

    s_ai_prompt_label = lv_label_create(ai_body);
    lv_obj_set_width(s_ai_prompt_label, LV_PCT(100));
    lv_label_set_long_mode(s_ai_prompt_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(s_ai_prompt_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_ai_prompt_label, UI_COLOR_TEXT_MUTED, 0);

    lv_obj_t *ai_row = add_row(ai_body);
    add_button(ai_row, "清空对话", ai_clear_clicked_cb, NULL, UI_COLOR_DANGER);
}

static void build_tab_time_word(lv_obj_t *pane)
{
    lv_obj_t *time_card = NULL;
    if (add_card(pane, "时间与时区", &time_card) != NULL) {
        lv_obj_t *tz_row = add_row(time_card);
        static const char *const tz_presets[] = { "CST-8", "UTC0", "JST-9", "EST5" };
        for (size_t i = 0; i < sizeof(tz_presets) / sizeof(tz_presets[0]); i++) {
            add_button(tz_row, tz_presets[i], tz_clicked_cb, tz_presets[i], UI_COLOR_SURFACE_ALT);
        }

        lv_obj_t *time_row = add_row(time_card);
        add_button(time_row, "NTP 校时", sync_ntp_cb, NULL, UI_COLOR_PRIMARY);
        add_button(time_row, "当前城市", city_clicked_cb, NULL, UI_COLOR_SURFACE_ALT);

        s_tz_state_label = lv_label_create(time_card);
        lv_obj_set_width(s_tz_state_label, LV_PCT(100));
        lv_obj_set_style_text_font(s_tz_state_label, ui_font(UI_FONT_SMALL), 0);
        lv_obj_set_style_text_color(s_tz_state_label, UI_COLOR_TEXT_MUTED, 0);
        lv_label_set_text(s_tz_state_label, "CST-8 · 未同步");
    }

    lv_obj_t *word_card = NULL;
    if (add_card(pane, "单词", &word_card) != NULL) {
        lv_obj_t *word_info = add_row(word_card);
        lv_obj_t *book_name = lv_label_create(word_info);
        lv_label_set_text(book_name, "当前词书");
        lv_obj_set_style_text_font(book_name, ui_font(UI_FONT_BODY), 0);
        lv_obj_set_style_text_color(book_name, UI_COLOR_TEXT, 0);

        s_word_book_label = lv_label_create(word_info);
        lv_obj_set_flex_grow(s_word_book_label, 1);
        lv_obj_set_style_text_align(s_word_book_label, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_style_text_font(s_word_book_label, ui_font(UI_FONT_BODY), 0);
        lv_obj_set_style_text_color(s_word_book_label, UI_COLOR_PRIMARY, 0);

        lv_obj_t *cloud_row = add_row(word_card);
        s_word_cloud_btn = add_button(cloud_row, "切换下一本词书", word_book_cycle_cb,
                                      NULL, UI_COLOR_SURFACE_ALT);

        lv_obj_t *word_row = add_row(word_card);
        add_button(word_row, "每日 -5", word_count_down_cb, NULL, UI_COLOR_SURFACE_ALT);
        add_button(word_row, "每日 +5", word_count_up_cb, NULL, UI_COLOR_SURFACE_ALT);
        add_button(word_row, "清空进度", word_reset_cb, NULL, UI_COLOR_DANGER);

        s_word_stats_label = lv_label_create(word_card);
        lv_obj_set_width(s_word_stats_label, LV_PCT(100));
        lv_obj_set_style_text_font(s_word_stats_label, ui_font(UI_FONT_SMALL), 0);
        lv_obj_set_style_text_color(s_word_stats_label, UI_COLOR_TEXT_MUTED, 0);
    }
}

static void build_tab_security(lv_obj_t *pane)
{
    lv_obj_t *sec_card = NULL;
    if (add_card(pane, "局域网与安全", &sec_card) == NULL) {
        return;
    }

    s_url_label = lv_label_create(sec_card);
    lv_obj_set_width(s_url_label, LV_PCT(100));
    lv_label_set_long_mode(s_url_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(s_url_label, ui_font(UI_FONT_TITLE), 0);
    lv_obj_set_style_text_color(s_url_label, UI_COLOR_PRIMARY, 0);

    s_auth_label = lv_label_create(sec_card);
    lv_obj_set_width(s_auth_label, LV_PCT(100));
    lv_label_set_long_mode(s_auth_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(s_auth_label, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(s_auth_label, UI_COLOR_TEXT_SUB, 0);

    lv_obj_t *sec_row = add_row(sec_card);
    add_button(sec_row, "生成并开启 token", auth_enable_cb, NULL, UI_COLOR_PRIMARY);
    add_button(sec_row, "关闭鉴权", auth_disable_cb, NULL, UI_COLOR_SURFACE_ALT);

    s_relay_label = lv_label_create(sec_card);
    lv_obj_set_width(s_relay_label, LV_PCT(100));
    lv_label_set_long_mode(s_relay_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(s_relay_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_relay_label, UI_COLOR_TEXT_MUTED, 0);
}

static void build_tab_device(lv_obj_t *pane)
{
    lv_obj_t *info_card = NULL;
    if (add_card(pane, "设备信息", &info_card) == NULL) {
        return;
    }

    add_kv_row(info_card, "固件", 0);
    add_kv_row(info_card, "IDF", 1);
    add_kv_row(info_card, "IP", 2);
    add_kv_row(info_card, "MAC", 3);
    add_kv_row(info_card, "存储", 4);
    add_kv_row(info_card, "时区", 5);
    add_kv_row(info_card, "天气", 6);
    add_kv_wide_row(info_card, "网页地址", 7);

    lv_obj_t *info_row = add_row(info_card);
    add_button(info_row, "重启设备", reboot_cb, NULL, UI_COLOR_DANGER);
}

static void settings_content_build(void)
{
    if (s_detail_pane == NULL) {
        return;
    }
    settings_content_destroy();

    switch (s_active_tab) {
    case SET_TAB_DISPLAY:
        build_tab_display(s_detail_pane);
        break;
    case SET_TAB_AI_VOICE:
        build_tab_ai_voice(s_detail_pane);
        break;
    case SET_TAB_TIME_WORD:
        build_tab_time_word(s_detail_pane);
        break;
    case SET_TAB_SECURITY:
        build_tab_security(s_detail_pane);
        break;
    case SET_TAB_DEVICE:
        build_tab_device(s_detail_pane);
        break;
    default:
        break;
    }
    s_content_built = true;
}

static void nav_style_update(void)
{
    for (int i = 0; i < SET_TAB_COUNT; i++) {
        if (s_nav_btn[i] == NULL) {
            continue;
        }
        const bool active = ((settings_tab_t)i == s_active_tab);
        page_style_button(s_nav_btn[i],
                          active ? UI_COLOR_PRIMARY : UI_COLOR_PILL_BG,
                          active ? UI_COLOR_ON_PRIMARY : UI_COLOR_TEXT_SUB,
                          false);
        lv_obj_set_style_radius(s_nav_btn[i], 12, 0);
        lv_obj_t *lbl = lv_obj_get_child(s_nav_btn[i], 0);
        if (lbl != NULL) {
            lv_obj_set_style_text_color(lbl,
                                        active ? UI_COLOR_ON_PRIMARY : UI_COLOR_TEXT_SUB, 0);
        }
    }
}

static void nav_tab_cb(lv_event_t *e)
{
    const settings_tab_t next = (settings_tab_t)(intptr_t)lv_event_get_user_data(e);
    if (next >= SET_TAB_COUNT || next == s_active_tab) {
        return;
    }
    /* Flush pending slider writes before tearing down the display tab. */
    slider_save_flush();

    s_active_tab = next;
    s_scroll_y = 0;
    nav_style_update();
    settings_content_build();
    refresh_active_tab();
    if (s_detail_pane != NULL) {
        lv_obj_scroll_to_y(s_detail_pane, 0, LV_ANIM_OFF);
    }
}

/* ------------------------------------------------------------------------ */
/* Page lifecycle                                                            */
/* ------------------------------------------------------------------------ */

static esp_err_t settings_create(lv_obj_t *parent)
{
    /* Zero outer scroll: left nav stays fixed, right pane scrolls. */
    lv_obj_remove_flag(parent, LV_OBJ_FLAG_SCROLLABLE);

    (void)page_header_create(parent, "设置");

    s_pending.brightness = sys_config_get_i32_or(SYS_KEY_BRIGHTNESS, 100);
    s_pending.idle_brightness = sys_config_get_i32_or(SYS_KEY_IDLE_BRIGHT, 100);
    if (s_pending.idle_brightness < 5) {
        s_pending.idle_brightness = 5;
    }
    s_pending.idle_timeout = sys_config_get_i32_or(SYS_KEY_IDLE_TIMEOUT, 30);
    if (s_pending.idle_timeout < 0) {
        s_pending.idle_timeout = 0;
    }
    s_last_idle_timeout = (s_pending.idle_timeout >= s_idle_timeout.min &&
                           s_pending.idle_timeout <= s_idle_timeout.max)
                              ? s_pending.idle_timeout
                              : 30;
    s_pending.brightness_dirty = false;
    s_pending.idle_brightness_dirty = false;
    s_pending.idle_timeout_dirty = false;

    s_word_daily = word_get_daily_count();
    if (s_word_daily < 1u) s_word_daily = 1u;
    if (s_word_daily > 100u) s_word_daily = 100u;

    /* 2-column Bento split */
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

    /* Left navigation rail */
    lv_obj_t *nav = lv_obj_create(split);
    if (nav == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(nav);
    lv_obj_set_width(nav, 192);
    lv_obj_set_height(nav, LV_PCT(100));
    page_style_surface(nav, UI_CARD_RADIUS);
    lv_obj_set_style_pad_all(nav, 10, 0);
    lv_obj_set_style_pad_row(nav, 8, 0);
    lv_obj_set_flex_flow(nav, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(nav, LV_OBJ_FLAG_SCROLLABLE);

    for (int i = 0; i < SET_TAB_COUNT; i++) {
        lv_obj_t *btn = lv_button_create(nav);
        if (btn == NULL) {
            continue;
        }
        s_nav_btn[i] = btn;
        lv_obj_set_width(btn, LV_PCT(100));
        lv_obj_set_height(btn, 48);
        lv_obj_set_style_pad_hor(btn, 14, 0);

        lv_obj_t *lbl = lv_label_create(btn);
        lv_label_set_text(lbl, s_tab_names[i]);
        lv_obj_set_style_text_font(lbl, ui_font(UI_FONT_BODY), 0);
        lv_obj_align(lbl, LV_ALIGN_LEFT_MID, 0, 0);

        lv_obj_add_event_cb(btn, nav_tab_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
    nav_style_update();

    /* Right detail pane (scrollable) */
    s_detail_pane = lv_obj_create(split);
    if (s_detail_pane == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(s_detail_pane);
    lv_obj_set_flex_grow(s_detail_pane, 1);
    lv_obj_set_height(s_detail_pane, LV_PCT(100));
    lv_obj_set_flex_flow(s_detail_pane, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_detail_pane, 12, 0);
    lv_obj_set_style_pad_right(s_detail_pane, 4, 0);
    lv_obj_add_flag(s_detail_pane, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_detail_pane, LV_DIR_VER);

    s_slider_timer = lv_timer_create(settings_tick, 250, NULL);
    if (s_slider_timer != NULL) {
        lv_timer_pause(s_slider_timer);
    }
    s_save_timer = lv_timer_create(slider_save_tick, 600, NULL);
    if (s_save_timer != NULL) {
        lv_timer_pause(s_save_timer);
    }
    s_bright_pending = s_pending.brightness;
    s_bright_timer = lv_timer_create(brightness_apply_tick, 50, NULL);
    if (s_bright_timer != NULL) {
        lv_timer_pause(s_bright_timer);
    }

    (void)ui_event_subscribe(CALENDAR_EVENT, CALENDAR_EVENT_SYNC_RESULT,
                             sizeof(esp_err_t), settings_on_sync_result);

    SYS_LOGD(TAG, "settings 2-column Bento shell built");
    return ESP_OK;
}

static esp_err_t settings_on_show(void)
{
    if (!s_pending.idle_timeout_dirty) {
        int32_t stored = sys_config_get_i32_or(SYS_KEY_IDLE_TIMEOUT, 30);
        if (stored < 0) stored = 0;
        s_pending.idle_timeout = stored;
        if (stored >= s_idle_timeout.min && stored <= s_idle_timeout.max) {
            s_last_idle_timeout = stored;
        }
    }

    if (!s_content_built) {
        settings_content_build();
    } else if (s_active_tab == SET_TAB_DISPLAY) {
        never_sleep_ui_sync();
        idle_cfg_buttons_sync();
    }

    refresh_active_tab();

    if (s_detail_pane != NULL && s_scroll_y > 0) {
        lv_obj_scroll_to_y(s_detail_pane, s_scroll_y, LV_ANIM_OFF);
    }

    if (s_slider_timer != NULL) {
        lv_timer_resume(s_slider_timer);
    }
    if (s_save_timer != NULL) {
        lv_timer_resume(s_save_timer);
    }
    return ESP_OK;
}

static esp_err_t settings_on_hide(void)
{
    if (s_slider_timer != NULL) {
        lv_timer_pause(s_slider_timer);
    }
    if (s_bright_timer != NULL) {
        if (lv_timer_get_paused(s_bright_timer) == false) {
            (void)th_bsp_set_brightness((uint8_t)s_bright_pending);
        }
        lv_timer_pause(s_bright_timer);
    }
    if (s_save_timer != NULL) {
        slider_save_flush();
        lv_timer_pause(s_save_timer);
    }

    if (s_detail_pane != NULL) {
        lv_anim_delete(s_detail_pane, NULL);
        s_scroll_y = lv_obj_get_scroll_y(s_detail_pane);
    }

    settings_content_destroy();
    return ESP_OK;
}

static esp_err_t settings_on_tick(void)
{
    refresh_active_tab();
    return ESP_OK;
}

const ui_page_t page_settings = {
    .id = UI_PAGE_SETTINGS,
    .name = "settings",
    .create = settings_create,
    .on_show = settings_on_show,
    .on_hide = settings_on_hide,
    .on_tick = settings_on_tick,
    .tick_period_ms = 5000,
};
