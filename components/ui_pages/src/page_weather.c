/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file page_weather.c
 * @brief Editorial dark-gallery Bento weather page for 800x480 touchscreen.
 *
 * Layout (zero-scroll 772x408 usable canvas):
 *   - Header (44 px): [Back] "天气"   [重新定位] [刷新]
 *   - Hero Split Row (flex_grow=1):
 *       Left  (~510 px): City + live/cache pill, huge temp + condition badge,
 *                        framed weather icon, and bottom dressing/umbrella advice.
 *       Right (250 px) : 3 stacked hairline metric tiles (体感温度 / 相对湿度 / 更新时间).
 *   - Forecast Bento Strip (98 px):
 *       3 equal-width forecast cards (date + precip, condition, min/max range).
 *
 * Shell stays allocated once; dynamic Bento content is destroyed on_hide and
 * rebuilt from cached weather_get() on_show (ROADMAP v1.8.3 §1).
 */

#include "pages_internal.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "ui_assets.h"
#include "weather_service.h"

static const char *TAG = "page_weather";

/* Shell container (never destroyed until page teardown) */
static lv_obj_t *s_body_wrap;

/* Dynamic content roots (destroyed on_hide, rebuilt on_show) */
static lv_obj_t *s_hero_row;
static lv_obj_t *s_fc_row;

/* Live labels inside dynamic content */
static lv_obj_t *s_city_label;
static lv_obj_t *s_status_pill;
static lv_obj_t *s_status_label;
static lv_obj_t *s_temp_label;
static lv_obj_t *s_cond_label;
static lv_obj_t *s_advice_label;
static lv_obj_t *s_feels_val;
static lv_obj_t *s_hum_val;
static lv_obj_t *s_upd_val;
static lv_obj_t *s_icon;
static lv_obj_t *s_icon_fallback;

static lv_obj_t *s_fc_date[3];
static lv_obj_t *s_fc_precip[3];
static lv_obj_t *s_fc_cond[3];
static lv_obj_t *s_fc_range[3];

static bool s_detect_pending;

static void refresh(void);
static void weather_content_clear(void);

/* ------------------------------------------------------------------------ */
/* Button callbacks                                                          */
/* ------------------------------------------------------------------------ */

static void city_clicked_cb(lv_event_t *e)
{
    (void)e;

    ui_toast("正在通过 IP 定位…");
    s_detect_pending = true;
    const esp_err_t err = weather_detect_location_async();
    if (err != ESP_OK) {
        s_detect_pending = false;
        ui_toast("定位失败：%s", esp_err_to_name(err));
    }
}

static void refresh_clicked_cb(lv_event_t *e)
{
    (void)e;
    esp_err_t err = weather_refresh_async();
    if (err == ESP_OK) {
        ui_toast("正在刷新天气…");
    } else {
        ui_toast("无法刷新：%s", esp_err_to_name(err));
    }
}

static lv_obj_t *header_action_btn(lv_obj_t *parent, const char *text,
                                   lv_color_t bg, lv_color_t fg, lv_event_cb_t cb)
{
    lv_obj_t *btn = lv_button_create(parent);
    if (btn == NULL) {
        return NULL;
    }
    lv_obj_set_height(btn, UI_TOUCH_MIN);
    lv_obj_set_width(btn, LV_SIZE_CONTENT);
    page_style_button(btn, bg, fg, true);
    lv_obj_set_style_pad_hor(btn, 18, 0);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_font(lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(lbl, fg, 0);
    lv_obj_center(lbl);

    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, NULL);
    return btn;
}

/* ------------------------------------------------------------------------ */
/* Refresh                                                                   */
/* ------------------------------------------------------------------------ */

static void set_status_badge(const char *text, lv_color_t color)
{
    if (s_status_label == NULL) {
        return;
    }
    lv_label_set_text(s_status_label, text);
    lv_obj_set_style_text_color(s_status_label, color, 0);
    if (s_status_pill != NULL) {
        lv_obj_set_style_border_color(s_status_pill, color, 0);
    }
}

static void refresh(void)
{
    if (s_temp_label == NULL) {
        return;
    }

    weather_data_t data;
    const bool have = (weather_get(&data) == ESP_OK);

    if (!have) {
        const char *city = weather_get_city();
        lv_label_set_text(s_city_label, (city != NULL && city[0]) ? city : "未设置城市");
        set_status_badge("待同步", UI_COLOR_TEXT_MUTED);
        lv_label_set_text(s_temp_label, "--°");
        lv_label_set_text(s_cond_label, "正在通过 IP 自动定位…");
        lv_obj_set_style_text_color(s_cond_label, UI_COLOR_TEXT_MUTED, 0);
        if (s_advice_label != NULL) {
            lv_label_set_text(s_advice_label, "联网后将自动获取实时天气与穿衣建议");
        }
        if (s_feels_val != NULL) lv_label_set_text(s_feels_val, "--");
        if (s_hum_val != NULL) lv_label_set_text(s_hum_val, "--");
        if (s_upd_val != NULL) lv_label_set_text(s_upd_val, "--");
        if (s_icon != NULL) lv_obj_add_flag(s_icon, LV_OBJ_FLAG_HIDDEN);
        if (s_icon_fallback != NULL) {
            lv_label_set_text(s_icon_fallback, "--");
            lv_obj_remove_flag(s_icon_fallback, LV_OBJ_FLAG_HIDDEN);
        }
        for (int i = 0; i < 3; i++) {
            if (s_fc_date[i] != NULL) lv_label_set_text(s_fc_date[i], "--");
            if (s_fc_precip[i] != NULL) lv_label_set_text(s_fc_precip[i], "");
            if (s_fc_cond[i] != NULL) lv_label_set_text(s_fc_cond[i], "等待预报");
            if (s_fc_range[i] != NULL) lv_label_set_text(s_fc_range[i], "--° / --°");
        }
        return;
    }

    const char *city = data.city[0] ? data.city : weather_get_city();
    lv_label_set_text(s_city_label, (city != NULL && city[0]) ? city : "当前位置");
    lv_label_set_text_fmt(s_temp_label, "%.0f°", (double)data.temp);
    lv_label_set_text(s_cond_label, data.condition[0] ? data.condition : "实时天气");
    lv_obj_set_style_text_color(s_cond_label, UI_COLOR_ACCENT, 0);

    const int64_t now = sys_time_ts();
    const bool stale = (data.update_ts > 0 && now > 0) &&
                       ((now - data.update_ts) > WEATHER_STALE_AFTER_S);
    set_status_badge(stale ? "缓存" : "实时", stale ? UI_COLOR_WARNING : UI_COLOR_SUCCESS);

    char updated[48] = "未知";
    if (data.update_ts > 0) {
        const time_t ts = (time_t)data.update_ts;
        struct tm tm_local;
        if (localtime_r(&ts, &tm_local) != NULL) {
            snprintf(updated, sizeof(updated), "%02d-%02d %02d:%02d",
                     tm_local.tm_mon + 1, tm_local.tm_mday,
                     tm_local.tm_hour, tm_local.tm_min);
        }
    }

    if (s_feels_val != NULL) {
        lv_label_set_text_fmt(s_feels_val, "%.0f°C", (double)data.feels_like);
    }
    if (s_hum_val != NULL) {
        lv_label_set_text_fmt(s_hum_val, "%d%%", data.humidity);
    }
    if (s_upd_val != NULL) {
        lv_label_set_text(s_upd_val, updated);
    }

    if (s_advice_label != NULL) {
        char adv[96];
        weather_advice_text(&data, adv, sizeof(adv));
        lv_label_set_text(s_advice_label, adv[0] ? adv : "体感舒适，适合日常安排");
    }

    const uint8_t start_idx = (data.forecast_count >= 4) ? 1 : 0;
    for (int i = 0; i < 3; i++) {
        const uint8_t fi = (uint8_t)(start_idx + i);
        if (fi < data.forecast_count) {
            const weather_forecast_day_t *d = &data.forecast[fi];
            const char *md = (strlen(d->date) >= 10) ? (d->date + 5) : d->date;
            if (s_fc_date[i] != NULL) {
                lv_label_set_text(s_fc_date[i], md[0] ? md : "--");
            }
            if (s_fc_precip[i] != NULL) {
                if (d->precip_prob >= 0) {
                    lv_label_set_text_fmt(s_fc_precip[i], "降水 %d%%", d->precip_prob);
                    lv_obj_set_style_text_color(
                        s_fc_precip[i],
                        d->precip_prob >= 40 ? UI_COLOR_ACCENT : UI_COLOR_TEXT_MUTED, 0);
                } else {
                    lv_label_set_text(s_fc_precip[i], "");
                }
            }
            if (s_fc_cond[i] != NULL) {
                lv_label_set_text(s_fc_cond[i], d->condition[0] ? d->condition : "--");
            }
            if (s_fc_range[i] != NULL) {
                lv_label_set_text_fmt(s_fc_range[i], "%.0f° / %.0f°",
                                      (double)d->temp_min, (double)d->temp_max);
            }
        } else {
            if (s_fc_date[i] != NULL) lv_label_set_text(s_fc_date[i], "--");
            if (s_fc_precip[i] != NULL) lv_label_set_text(s_fc_precip[i], "");
            if (s_fc_cond[i] != NULL) lv_label_set_text(s_fc_cond[i], "暂无数据");
            if (s_fc_range[i] != NULL) lv_label_set_text(s_fc_range[i], "--° / --°");
        }
    }

    const char *src = ui_assets_weather_src(data.icon);
    if (s_icon != NULL) {
        if (src != NULL) {
            lv_image_set_src(s_icon, src);
            lv_obj_remove_flag(s_icon, LV_OBJ_FLAG_HIDDEN);
            if (s_icon_fallback != NULL) {
                lv_obj_add_flag(s_icon_fallback, LV_OBJ_FLAG_HIDDEN);
            }
        } else {
            lv_obj_add_flag(s_icon, LV_OBJ_FLAG_HIDDEN);
            if (s_icon_fallback != NULL) {
                lv_label_set_text(s_icon_fallback, data.condition);
                lv_obj_remove_flag(s_icon_fallback, LV_OBJ_FLAG_HIDDEN);
            }
        }
    }
}

/* ------------------------------------------------------------------------ */
/* Bento builders (dynamic content)                                          */
/* ------------------------------------------------------------------------ */

static lv_obj_t *metric_tile_create(lv_obj_t *parent, const char *caption,
                                    ui_font_role_t val_font, lv_obj_t **out_val)
{
    lv_obj_t *tile = lv_obj_create(parent);
    if (tile == NULL) {
        return NULL;
    }
    lv_obj_remove_style_all(tile);
    lv_obj_set_width(tile, LV_PCT(100));
    lv_obj_set_flex_grow(tile, 1);
    page_style_surface(tile, UI_CARD_RADIUS - 2);
    lv_obj_set_style_pad_hor(tile, 16, 0);
    lv_obj_set_style_pad_ver(tile, 10, 0);
    lv_obj_set_flex_flow(tile, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(tile, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(tile, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *cap = lv_label_create(tile);
    lv_label_set_text(cap, caption);
    lv_obj_set_style_text_font(cap, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(cap, UI_COLOR_TEXT_MUTED, 0);

    lv_obj_t *val = lv_label_create(tile);
    lv_label_set_text(val, "--");
    lv_obj_set_style_text_font(val, ui_font(val_font), 0);
    lv_obj_set_style_text_color(val, UI_COLOR_TEXT, 0);

    if (out_val != NULL) {
        *out_val = val;
    }
    return tile;
}

static bool forecast_card_create(lv_obj_t *parent, int idx)
{
    lv_obj_t *card = lv_obj_create(parent);
    if (card == NULL) {
        return false;
    }
    lv_obj_remove_style_all(card);
    lv_obj_set_flex_grow(card, 1);
    lv_obj_set_height(card, LV_PCT(100));
    page_style_surface(card, UI_CARD_RADIUS - 2);
    lv_obj_set_style_pad_hor(card, 14, 0);
    lv_obj_set_style_pad_ver(card, 10, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    /* Top line: date on left, precip probability on right */
    lv_obj_t *top = lv_obj_create(card);
    lv_obj_remove_style_all(top);
    lv_obj_set_width(top, LV_PCT(100));
    lv_obj_set_height(top, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(top, LV_OBJ_FLAG_SCROLLABLE);

    s_fc_date[idx] = lv_label_create(top);
    lv_label_set_text(s_fc_date[idx], "--");
    lv_obj_set_style_text_font(s_fc_date[idx], ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_fc_date[idx], UI_COLOR_TEXT_SUB, 0);

    s_fc_precip[idx] = lv_label_create(top);
    lv_label_set_text(s_fc_precip[idx], "");
    lv_obj_set_style_text_font(s_fc_precip[idx], ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_fc_precip[idx], UI_COLOR_TEXT_MUTED, 0);

    /* Bottom line: condition on left, min/max temp on right */
    lv_obj_t *bot = lv_obj_create(card);
    lv_obj_remove_style_all(bot);
    lv_obj_set_width(bot, LV_PCT(100));
    lv_obj_set_height(bot, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(bot, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bot, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(bot, 8, 0);
    lv_obj_remove_flag(bot, LV_OBJ_FLAG_SCROLLABLE);

    s_fc_cond[idx] = lv_label_create(bot);
    lv_obj_set_flex_grow(s_fc_cond[idx], 1);
    lv_label_set_long_mode(s_fc_cond[idx], LV_LABEL_LONG_MODE_DOTS);
    lv_label_set_text(s_fc_cond[idx], "--");
    lv_obj_set_style_text_font(s_fc_cond[idx], ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(s_fc_cond[idx], UI_COLOR_TEXT, 0);

    s_fc_range[idx] = lv_label_create(bot);
    lv_label_set_text(s_fc_range[idx], "--° / --°");
    lv_obj_set_style_text_font(s_fc_range[idx], ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(s_fc_range[idx], UI_COLOR_PRIMARY, 0);

    return true;
}

static void weather_content_build(void)
{
    if (s_body_wrap == NULL || s_hero_row != NULL) {
        return;
    }

    /* ---- Main Asymmetric Hero Split Row ---- */
    s_hero_row = lv_obj_create(s_body_wrap);
    if (s_hero_row == NULL) {
        return;
    }
    lv_obj_remove_style_all(s_hero_row);
    lv_obj_set_width(s_hero_row, LV_PCT(100));
    lv_obj_set_flex_grow(s_hero_row, 1);
    lv_obj_set_flex_flow(s_hero_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(s_hero_row, 12, 0);
    lv_obj_remove_flag(s_hero_row, LV_OBJ_FLAG_SCROLLABLE);

    /* Left Hero Bento Card */
    lv_obj_t *hero = lv_obj_create(s_hero_row);
    if (hero == NULL) {
        weather_content_clear();
        return;
    }
    lv_obj_remove_style_all(hero);
    lv_obj_set_flex_grow(hero, 1);
    lv_obj_set_height(hero, LV_PCT(100));
    page_style_surface(hero, UI_CARD_RADIUS);
    lv_obj_set_style_pad_hor(hero, 20, 0);
    lv_obj_set_style_pad_ver(hero, 16, 0);
    lv_obj_set_flex_flow(hero, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(hero, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);
    lv_obj_remove_flag(hero, LV_OBJ_FLAG_SCROLLABLE);

    /* Upper section of Hero: left (city + giant temp + condition), right (icon box) */
    lv_obj_t *hero_main = lv_obj_create(hero);
    lv_obj_remove_style_all(hero_main);
    lv_obj_set_width(hero_main, LV_PCT(100));
    lv_obj_set_flex_grow(hero_main, 1);
    lv_obj_set_flex_flow(hero_main, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(hero_main, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(hero_main, 14, 0);
    lv_obj_remove_flag(hero_main, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *hero_left = lv_obj_create(hero_main);
    lv_obj_remove_style_all(hero_left);
    lv_obj_set_flex_grow(hero_left, 1);
    lv_obj_set_height(hero_left, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(hero_left, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(hero_left, 6, 0);
    lv_obj_remove_flag(hero_left, LV_OBJ_FLAG_SCROLLABLE);

    /* City + status pill */
    lv_obj_t *city_row = lv_obj_create(hero_left);
    lv_obj_remove_style_all(city_row);
    lv_obj_set_width(city_row, LV_PCT(100));
    lv_obj_set_height(city_row, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(city_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(city_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(city_row, 10, 0);
    lv_obj_remove_flag(city_row, LV_OBJ_FLAG_SCROLLABLE);

    s_city_label = lv_label_create(city_row);
    lv_obj_set_style_text_font(s_city_label, ui_font(UI_FONT_TITLE), 0);
    lv_obj_set_style_text_color(s_city_label, UI_COLOR_TEXT, 0);
    lv_label_set_text(s_city_label, "正在定位…");

    s_status_pill = lv_obj_create(city_row);
    lv_obj_remove_style_all(s_status_pill);
    lv_obj_set_size(s_status_pill, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(s_status_pill, UI_COLOR_PILL_BG, 0);
    lv_obj_set_style_bg_opa(s_status_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_status_pill, 1, 0);
    lv_obj_set_style_border_color(s_status_pill, UI_COLOR_BORDER, 0);
    lv_obj_set_style_border_opa(s_status_pill, LV_OPA_60, 0);
    lv_obj_set_style_radius(s_status_pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(s_status_pill, 10, 0);
    lv_obj_set_style_pad_ver(s_status_pill, 2, 0);
    lv_obj_remove_flag(s_status_pill, LV_OBJ_FLAG_SCROLLABLE);

    s_status_label = lv_label_create(s_status_pill);
    lv_obj_set_style_text_font(s_status_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_status_label, UI_COLOR_TEXT_MUTED, 0);
    lv_label_set_text(s_status_label, "待同步");

    /* Giant temperature + condition side by side */
    lv_obj_t *temp_row = lv_obj_create(hero_left);
    lv_obj_remove_style_all(temp_row);
    lv_obj_set_width(temp_row, LV_PCT(100));
    lv_obj_set_height(temp_row, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(temp_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(temp_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(temp_row, 14, 0);
    lv_obj_remove_flag(temp_row, LV_OBJ_FLAG_SCROLLABLE);

    s_temp_label = lv_label_create(temp_row);
    lv_obj_set_style_text_font(s_temp_label, ui_font(UI_FONT_HUGE), 0);
    lv_obj_set_style_text_color(s_temp_label, UI_COLOR_TEXT, 0);
    lv_label_set_text(s_temp_label, "--°");

    lv_obj_t *cond_pill = lv_obj_create(temp_row);
    lv_obj_remove_style_all(cond_pill);
    lv_obj_set_size(cond_pill, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(cond_pill, UI_COLOR_PILL_BG, 0);
    lv_obj_set_style_bg_opa(cond_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(cond_pill, 1, 0);
    lv_obj_set_style_border_color(cond_pill, UI_COLOR_BORDER, 0);
    lv_obj_set_style_border_opa(cond_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(cond_pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(cond_pill, 12, 0);
    lv_obj_set_style_pad_ver(cond_pill, 4, 0);
    lv_obj_set_style_margin_bottom(cond_pill, 8, 0);
    lv_obj_remove_flag(cond_pill, LV_OBJ_FLAG_SCROLLABLE);

    s_cond_label = lv_label_create(cond_pill);
    lv_obj_set_style_text_font(s_cond_label, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(s_cond_label, UI_COLOR_ACCENT, 0);
    lv_label_set_text(s_cond_label, "--");

    /* Framed icon tile on right of Hero */
    lv_obj_t *icon_box = lv_obj_create(hero_main);
    lv_obj_remove_style_all(icon_box);
    lv_obj_set_size(icon_box, 108, 108);
    lv_obj_set_style_bg_color(icon_box, UI_COLOR_PILL_BG, 0);
    lv_obj_set_style_bg_opa(icon_box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(icon_box, 1, 0);
    lv_obj_set_style_border_color(icon_box, UI_COLOR_BORDER, 0);
    lv_obj_set_style_border_opa(icon_box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(icon_box, UI_CARD_RADIUS, 0);
    lv_obj_remove_flag(icon_box, LV_OBJ_FLAG_SCROLLABLE);

    s_icon = ui_assets_image_create(icon_box, "w_sunny", 82);
    if (s_icon != NULL) {
        lv_obj_align(s_icon, LV_ALIGN_CENTER, 0, 0);
    }
    s_icon_fallback = lv_label_create(icon_box);
    lv_obj_set_style_text_font(s_icon_fallback, ui_font(UI_FONT_TITLE), 0);
    lv_obj_set_style_text_color(s_icon_fallback, UI_COLOR_TEXT_MUTED, 0);
    lv_obj_align(s_icon_fallback, LV_ALIGN_CENTER, 0, 0);
    lv_label_set_text(s_icon_fallback, "");
    lv_obj_add_flag(s_icon_fallback, LV_OBJ_FLAG_HIDDEN);

    /* Advice footer strip inside Hero card */
    lv_obj_t *advice_bar = lv_obj_create(hero);
    lv_obj_remove_style_all(advice_bar);
    lv_obj_set_width(advice_bar, LV_PCT(100));
    lv_obj_set_height(advice_bar, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(advice_bar, UI_COLOR_PILL_BG, 0);
    lv_obj_set_style_bg_opa(advice_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(advice_bar, 1, 0);
    lv_obj_set_style_border_color(advice_bar, UI_COLOR_BORDER, 0);
    lv_obj_set_style_border_opa(advice_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(advice_bar, 10, 0);
    lv_obj_set_style_pad_hor(advice_bar, 12, 0);
    lv_obj_set_style_pad_ver(advice_bar, 8, 0);
    lv_obj_remove_flag(advice_bar, LV_OBJ_FLAG_SCROLLABLE);

    s_advice_label = lv_label_create(advice_bar);
    lv_obj_set_width(s_advice_label, LV_PCT(100));
    lv_label_set_long_mode(s_advice_label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(s_advice_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_advice_label, UI_COLOR_TEXT_SUB, 0);
    lv_label_set_text(s_advice_label, "");

    /* Right Metrics Column (3 stacked Bento tiles) */
    lv_obj_t *metrics_col = lv_obj_create(s_hero_row);
    if (metrics_col == NULL) {
        weather_content_clear();
        return;
    }
    lv_obj_remove_style_all(metrics_col);
    lv_obj_set_width(metrics_col, 248);
    lv_obj_set_height(metrics_col, LV_PCT(100));
    lv_obj_set_flex_flow(metrics_col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(metrics_col, 10, 0);
    lv_obj_remove_flag(metrics_col, LV_OBJ_FLAG_SCROLLABLE);

    if (metric_tile_create(metrics_col, "体感温度", UI_FONT_TITLE, &s_feels_val) == NULL ||
        metric_tile_create(metrics_col, "相对湿度", UI_FONT_TITLE, &s_hum_val) == NULL ||
        metric_tile_create(metrics_col, "更新时间", UI_FONT_BODY, &s_upd_val) == NULL) {
        weather_content_clear();
        return;
    }

    /* ---- Bottom 3-Day Forecast Bento Strip ---- */
    s_fc_row = lv_obj_create(s_body_wrap);
    if (s_fc_row == NULL) {
        weather_content_clear();
        return;
    }
    lv_obj_remove_style_all(s_fc_row);
    lv_obj_set_width(s_fc_row, LV_PCT(100));
    lv_obj_set_height(s_fc_row, 96);
    lv_obj_set_flex_flow(s_fc_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(s_fc_row, 10, 0);
    lv_obj_remove_flag(s_fc_row, LV_OBJ_FLAG_SCROLLABLE);

    for (int i = 0; i < 3; i++) {
        if (!forecast_card_create(s_fc_row, i)) {
            weather_content_clear();
            return;
        }
    }
}

static void weather_content_clear(void)
{
    if (s_hero_row != NULL) {
        lv_obj_delete(s_hero_row);
        s_hero_row = NULL;
    }
    if (s_fc_row != NULL) {
        lv_obj_delete(s_fc_row);
        s_fc_row = NULL;
    }
    for (int i = 0; i < 3; i++) {
        s_fc_date[i] = NULL;
        s_fc_precip[i] = NULL;
        s_fc_cond[i] = NULL;
        s_fc_range[i] = NULL;
    }
    s_city_label = NULL;
    s_status_pill = NULL;
    s_status_label = NULL;
    s_temp_label = NULL;
    s_cond_label = NULL;
    s_advice_label = NULL;
    s_feels_val = NULL;
    s_hum_val = NULL;
    s_upd_val = NULL;
    s_icon = NULL;
    s_icon_fallback = NULL;
}

/* ------------------------------------------------------------------------ */
/* Page lifecycle                                                            */
/* ------------------------------------------------------------------------ */

static esp_err_t weather_create(lv_obj_t *parent)
{
    lv_obj_remove_flag(parent, LV_OBJ_FLAG_SCROLLABLE);

    /* Sleek header row with integrated actions (saves 56 px for Bento canvas) */
    lv_obj_t *header = lv_obj_create(parent);
    if (header == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(header);
    lv_obj_set_width(header, LV_PCT(100));
    lv_obj_set_height(header, UI_TOUCH_MIN);
    lv_obj_set_flex_flow(header, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(header, 10, 0);
    lv_obj_remove_flag(header, LV_OBJ_FLAG_SCROLLABLE);

    (void)page_back_button_create(header);

    lv_obj_t *title = lv_label_create(header);
    lv_label_set_text(title, "天气");
    lv_obj_set_style_text_font(title, ui_font(UI_FONT_TITLE), 0);
    lv_obj_set_style_text_color(title, UI_COLOR_TEXT, 0);
    lv_obj_set_flex_grow(title, 1);

    (void)header_action_btn(header, "重新定位", UI_COLOR_SURFACE_ALT, UI_COLOR_TEXT,
                            city_clicked_cb);
    (void)header_action_btn(header, "刷新", UI_COLOR_PRIMARY, UI_COLOR_ON_PRIMARY,
                            refresh_clicked_cb);

    /* Shell wrapper for dynamic Bento content */
    s_body_wrap = lv_obj_create(parent);
    if (s_body_wrap == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(s_body_wrap);
    lv_obj_set_width(s_body_wrap, LV_PCT(100));
    lv_obj_set_flex_grow(s_body_wrap, 1);
    lv_obj_set_flex_flow(s_body_wrap, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_body_wrap, 12, 0);
    lv_obj_remove_flag(s_body_wrap, LV_OBJ_FLAG_SCROLLABLE);

    weather_content_build();
    refresh();

    (void)ui_event_bind(WEATHER_EVENT, WEATHER_EVENT_UPDATED, UI_PAGE_WEATHER, 0);
    (void)ui_event_bind(WEATHER_EVENT, WEATHER_EVENT_REFRESH_FAILED, UI_PAGE_WEATHER,
                        sizeof(esp_err_t));
    SYS_LOGD(TAG, "weather page built");
    return ESP_OK;
}

static esp_err_t weather_on_show(void)
{
    weather_content_build();
    refresh();
    return ESP_OK;
}

static esp_err_t weather_on_hide(void)
{
    weather_content_clear();
    return ESP_OK;
}

static esp_err_t weather_on_event(int32_t event_id, void *data)
{
    if (event_id == WEATHER_EVENT_REFRESH_FAILED) {
        esp_err_t err = ESP_FAIL;
        if (data != NULL) {
            memcpy(&err, data, sizeof(err));
        }
        s_detect_pending = false;
        ui_toast("刷新失败(%s)，显示缓存", esp_err_to_name(err));
    }
    refresh();
    if (event_id == WEATHER_EVENT_UPDATED && s_detect_pending) {
        s_detect_pending = false;
        ui_toast("已定位到 %s", weather_get_city());
    }
    return ESP_OK;
}

const ui_page_t page_weather = {
    .id = UI_PAGE_WEATHER,
    .name = "weather",
    .create = weather_create,
    .on_show = weather_on_show,
    .on_hide = weather_on_hide,
    .on_event = weather_on_event,
};
