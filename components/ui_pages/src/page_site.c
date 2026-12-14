/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file page_site.c
 * @brief Personal site page: two full-bleed horizontal-swipe tiles via lv_tileview.
 *
 * Canvas inside 772x408 usable area (pad_row = 10):
 *   - Header (44 px): [Back] [ 热力图 | 博客 ] tab pill + domain + status pill + [刷新]
 *   - lv_tileview (772x354 px, horizontal swipe Tile 0 <-> Tile 1):
 *     * Tile 0 (772x354 px):
 *       - Profile Hero (62 px): 60x60 circular avatar (or initials) + @user / site +
 *         stats line + [ 近6月 | 全年 ] mode toggle
 *       - Large single-object custom-drawn heatmap (746x206 = 20 px month + 186 px grid):
 *         - 6M default: 26 cols x 7 rows, 22x22 px cells, 5 px gap (697x184)
 *         - 1Y full:    52 cols x 7 rows, 12x22 px cells, 2x5 px gap (726x184)
 *       - Bottom row (24 px): selected day detail + color legend + swipe hint
 *     * Tile 1 (772x354 px):
 *       - Blog header: "博客文章" + count pill + [JSON / RSS] pill + swipe hint
 *       - Vertical scrollable card list (3 full cards visible, description preview,
 *         short-click opens full detail modal overlay)
 */

#include "pages_internal.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_attr.h"
#include "site_service.h"

static const char *TAG = "page_site";

/* Heatmap geometry inside Tile 0 (card width 772, border 2, pad_hor 12 -> 746 px) */
#define HM_MAX_COLS      52
#define HM_ROWS          7
#define HM_LEFT_AXIS_W   19
#define HM_MONTH_H       20
#define HM_CELLS_H       186
#define HM_OBJ_W         746
#define HM_OBJ_H         (HM_MONTH_H + HM_CELLS_H) /* 206 */

typedef struct {
    int cols;
    int cell_w;
    int cell_h;
    int gap_x;
    int gap_y;
    int step_x;
    int step_y;
    int radius;
    int grid_w;
    int grid_x_ofs;
} hm_geom_t;

/* Large snapshots & avatar RGB565 buffer live in PSRAM BSS (LVGL task only). */
static EXT_RAM_BSS_ATTR site_github_data_t s_gh_view;
static EXT_RAM_BSS_ATTR site_blog_data_t s_blog_view;
static EXT_RAM_BSS_ATTR uint8_t s_avatar_view_buf[SITE_AVATAR_BYTES];

static lv_image_dsc_t s_avatar_dsc = {
    .header = {
        .magic = LV_IMAGE_HEADER_MAGIC,
        .cf = LV_COLOR_FORMAT_RGB565,
        .flags = 0,
        .w = SITE_AVATAR_SIZE,
        .h = SITE_AVATAR_SIZE,
        .stride = SITE_AVATAR_SIZE * 2,
    },
    .data_size = SITE_AVATAR_BYTES,
    .data = s_avatar_view_buf,
};

/* Widget handles */
static lv_obj_t *s_tab_gh;
static lv_obj_t *s_tab_blog;
static lv_obj_t *s_domain_label;
static lv_obj_t *s_status_pill;
static lv_obj_t *s_status_label;

static lv_obj_t *s_tileview;
static lv_obj_t *s_tile_gh;
static lv_obj_t *s_tile_blog;

static lv_obj_t *s_avatar_img;
static lv_obj_t *s_avatar_fallback;
static lv_obj_t *s_profile_name;
static lv_obj_t *s_profile_site;
static lv_obj_t *s_metric_total;
static lv_obj_t *s_metric_rest;
static lv_obj_t *s_btn_6m;
static lv_obj_t *s_btn_1y;

static lv_obj_t *s_heatmap;
static lv_obj_t *s_heatmap_detail;

static lv_obj_t *s_blog_count_pill;
static lv_obj_t *s_blog_src_pill;
static lv_obj_t *s_blog_src_label;
static lv_obj_t *s_blog_list;
static lv_obj_t *s_detail_overlay;

/* Grid lookup & dirty-check state */
static int16_t s_grid_day_idx[HM_MAX_COLS][HM_ROWS];
static int16_t s_selected_day_idx = -1;
static bool s_full_year;
static uint8_t s_active_tile_idx;
static uint32_t s_rendered_version;
static bool s_rendered_refreshing;
static bool s_manual_refresh_pending;

/* ------------------------------------------------------------------------ */
/* Helpers                                                                   */
/* ------------------------------------------------------------------------ */

static hm_geom_t current_hm_geom(void)
{
    if (s_full_year) {
        const int gw = 52 * 14 - 2; /* 726 */
        const hm_geom_t g = {
            .cols = 52,
            .cell_w = 12,
            .cell_h = 22,
            .gap_x = 2,
            .gap_y = 5,
            .step_x = 14,
            .step_y = 27,
            .radius = 3,
            .grid_w = gw,
            .grid_x_ofs = 0,
        };
        return g;
    }
    const int gw = 26 * 27 - 5; /* 697 */
    const int avail = HM_OBJ_W - HM_LEFT_AXIS_W;
    const hm_geom_t g = {
        .cols = 26,
        .cell_w = 22,
        .cell_h = 22,
        .gap_x = 5,
        .gap_y = 5,
        .step_x = 27,
        .step_y = 27,
        .radius = 5,
        .grid_w = gw,
        .grid_x_ofs = (avail > gw) ? ((avail - gw) / 2) : 0,
    };
    return g;
}

static int day_of_week_ymd(uint32_t ymd)
{
    int y = (int)(ymd / 10000u);
    const int m = (int)((ymd / 100u) % 100u);
    const int d = (int)(ymd % 100u);
    static const int t[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 3) {
        y -= 1;
    }
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7; /* 0=Sun..6=Sat */
}

static lv_color_t heatmap_level_color(uint8_t level)
{
    switch (level) {
    case 1:  return lv_color_hex(0x0E4429);
    case 2:  return lv_color_hex(0x006D32);
    case 3:  return lv_color_hex(0x26A641);
    case 4:  return UI_COLOR_SUCCESS; /* 0x34D399 */
    default: return UI_COLOR_SURFACE_ALT; /* 0x1C1C21 */
    }
}

static void strip_url_scheme(const char *url, char *out, size_t out_len)
{
    if (out == NULL || out_len == 0) {
        return;
    }
    if (url == NULL) {
        out[0] = '\0';
        return;
    }
    if (strncmp(url, "https://", 8) == 0) {
        strlcpy(out, url + 8, out_len);
    } else if (strncmp(url, "http://", 7) == 0) {
        strlcpy(out, url + 7, out_len);
    } else {
        strlcpy(out, url, out_len);
    }
}

static void make_initials(const char *name, char *out, size_t out_len)
{
    if (out == NULL || out_len < 3) {
        return;
    }
    if (name == NULL || name[0] == '\0') {
        strlcpy(out, "GH", out_len);
        return;
    }
    size_t n = 0;
    for (size_t i = 0; name[i] != '\0' && n < 2; i++) {
        const unsigned char c = (unsigned char)name[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
            out[n++] = (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : (char)c;
        }
    }
    if (n == 0) {
        strlcpy(out, "GH", out_len);
        return;
    }
    out[n] = '\0';
}

static lv_obj_t *create_pill(lv_obj_t *parent, const char *text, lv_color_t border_col,
                             lv_color_t text_col, lv_obj_t **out_label)
{
    lv_obj_t *pill = lv_obj_create(parent);
    if (pill == NULL) {
        return NULL;
    }
    lv_obj_remove_style_all(pill);
    lv_obj_set_size(pill, LV_SIZE_CONTENT, 20);
    lv_obj_set_style_bg_color(pill, UI_COLOR_PILL_BG, 0);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(pill, 1, 0);
    lv_obj_set_style_border_color(pill, border_col, 0);
    lv_obj_set_style_border_opa(pill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(pill, 8, 0);
    lv_obj_set_flex_flow(pill, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(pill, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(pill, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(pill, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *lbl = lv_label_create(pill);
    lv_label_set_text(lbl, text ? text : "");
    lv_obj_set_style_text_font(lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(lbl, text_col, 0);
    if (out_label != NULL) {
        *out_label = lbl;
    }
    return pill;
}

static void style_segmented_pair(lv_obj_t *active, lv_obj_t *inactive)
{
    if (active != NULL) {
        lv_obj_set_style_bg_color(active, UI_COLOR_PRIMARY, 0);
        lv_obj_set_style_bg_opa(active, LV_OPA_COVER, 0);
        lv_obj_t *al = lv_obj_get_child(active, 0);
        if (al != NULL) {
            lv_obj_set_style_text_color(al, UI_COLOR_ON_PRIMARY, 0);
        }
    }
    if (inactive != NULL) {
        lv_obj_set_style_bg_opa(inactive, LV_OPA_TRANSP, 0);
        lv_obj_t *il = lv_obj_get_child(inactive, 0);
        if (il != NULL) {
            lv_obj_set_style_text_color(il, UI_COLOR_TEXT_SUB, 0);
        }
    }
}

static void update_tab_buttons(void)
{
    if (s_tab_gh == NULL || s_tab_blog == NULL) {
        return;
    }
    if (s_active_tile_idx == 1) {
        style_segmented_pair(s_tab_blog, s_tab_gh);
    } else {
        style_segmented_pair(s_tab_gh, s_tab_blog);
    }
}

static void update_mode_buttons(void)
{
    if (s_btn_6m == NULL || s_btn_1y == NULL) {
        return;
    }
    if (s_full_year) {
        style_segmented_pair(s_btn_1y, s_btn_6m);
    } else {
        style_segmented_pair(s_btn_6m, s_btn_1y);
    }
}

static void update_selected_detail_label(void)
{
    if (s_heatmap_detail == NULL) {
        return;
    }
    if (!s_gh_view.valid || s_selected_day_idx < 0 ||
        s_selected_day_idx >= (int16_t)s_gh_view.day_count) {
        lv_label_set_text(s_heatmap_detail,
                          s_gh_view.valid ? "点击方格查看当日提交" : "等待同步 GitHub 热力图...");
        lv_obj_set_style_text_color(s_heatmap_detail, UI_COLOR_TEXT_SUB, 0);
        return;
    }

    static const char *const wdays[7] = { "日", "一", "二", "三", "四", "五", "六" };
    const uint32_t ymd = s_gh_view.yyyymmdd[s_selected_day_idx];
    const uint16_t cnt = s_gh_view.counts[s_selected_day_idx];
    const int wd = day_of_week_ymd(ymd);
    char buf[72];
    snprintf(buf, sizeof(buf), "%04u-%02u-%02u（周%s）· %u 次公开提交",
             (unsigned)(ymd / 10000u),
             (unsigned)((ymd / 100u) % 100u),
             (unsigned)(ymd % 100u),
             wdays[(wd >= 0 && wd < 7) ? wd : 0],
             (unsigned)cnt);
    lv_label_set_text(s_heatmap_detail, buf);
    lv_obj_set_style_text_color(s_heatmap_detail, UI_COLOR_TEXT, 0);
}

/* ------------------------------------------------------------------------ */
/* Heatmap custom draw & touch handler (1 single lv_obj_t)                   */
/* ------------------------------------------------------------------------ */

static void heatmap_draw_cb(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    if (obj == NULL || layer == NULL) {
        return;
    }

    const hm_geom_t g = current_hm_geom();
    lv_area_t obj_coords;
    lv_obj_get_coords(obj, &obj_coords);

    const int32_t grid_x0 = obj_coords.x1 + HM_LEFT_AXIS_W + g.grid_x_ofs;
    const int32_t grid_y0 = obj_coords.y1 + HM_MONTH_H;
    const lv_font_t *sm_font = ui_font(UI_FONT_SMALL);

    /* 1. Left weekday labels (一 / 三 / 五) */
    static const struct {
        const char *txt;
        int row;
    } wlabels[] = {
        { "一", 1 },
        { "三", 3 },
        { "五", 5 },
    };
    lv_draw_label_dsc_t ldsc;
    lv_draw_label_dsc_init(&ldsc);
    ldsc.font = sm_font;
    ldsc.color = UI_COLOR_TEXT_MUTED;
    ldsc.opa = LV_OPA_COVER;
    ldsc.text_static = 1;

    for (size_t i = 0; i < sizeof(wlabels) / sizeof(wlabels[0]); i++) {
        ldsc.text = wlabels[i].txt;
        lv_area_t la;
        la.x1 = obj_coords.x1;
        la.y1 = grid_y0 + wlabels[i].row * g.step_y + (g.cell_h - 16) / 2 - 1;
        la.x2 = obj_coords.x1 + HM_LEFT_AXIS_W - 2;
        la.y2 = la.y1 + 20;
        lv_draw_label(layer, &ldsc, &la);
    }

    /* 2. Top month labels (auto-placed when column month changes, >=3 cols gap) */
    if (s_gh_view.valid && s_gh_view.day_count > 0) {
        lv_draw_label_dsc_t mdsc;
        lv_draw_label_dsc_init(&mdsc);
        mdsc.font = sm_font;
        mdsc.color = UI_COLOR_TEXT_MUTED;
        mdsc.opa = LV_OPA_COVER;
        mdsc.text_local = 1;

        unsigned prev_month = 0;
        int last_lbl_col = -10;
        for (int col = 0; col < g.cols; col++) {
            int16_t first_idx = -1;
            for (int row = 0; row < HM_ROWS; row++) {
                if (s_grid_day_idx[col][row] >= 0) {
                    first_idx = s_grid_day_idx[col][row];
                    break;
                }
            }
            if (first_idx < 0 || first_idx >= (int16_t)s_gh_view.day_count) {
                continue;
            }
            const unsigned mon = (unsigned)((s_gh_view.yyyymmdd[first_idx] / 100u) % 100u);
            if (mon == 0 || mon > 12) {
                continue;
            }
            if (mon != prev_month) {
                prev_month = mon;
                if (col - last_lbl_col >= 3) {
                    char mbuf[12];
                    snprintf(mbuf, sizeof(mbuf), "%u月", mon);
                    mdsc.text = mbuf;
                    lv_area_t ma;
                    ma.x1 = grid_x0 + col * g.step_x;
                    ma.y1 = obj_coords.y1;
                    ma.x2 = ma.x1 + 48;
                    ma.y2 = ma.y1 + 19;
                    lv_draw_label(layer, &mdsc, &ma);
                    last_lbl_col = col;
                }
            }
        }
    }

    /* 3. Contribution cells (skip future empty trailing slots when data is valid) */
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.radius = g.radius;
    dsc.bg_opa = LV_OPA_COVER;

    for (int col = 0; col < g.cols; col++) {
        for (int row = 0; row < HM_ROWS; row++) {
            const int16_t idx = s_grid_day_idx[col][row];
            if (s_gh_view.valid && idx < 0) {
                continue;
            }
            uint8_t lvl = 0;
            bool selected = false;
            if (idx >= 0 && idx < (int16_t)s_gh_view.day_count && s_gh_view.valid) {
                lvl = s_gh_view.levels[idx];
                selected = (idx == s_selected_day_idx);
            }

            dsc.bg_color = heatmap_level_color(lvl);
            if (selected) {
                dsc.border_width = 2;
                dsc.border_color = UI_COLOR_PRIMARY;
                dsc.border_opa = LV_OPA_COVER;
            } else {
                dsc.border_width = 0;
                dsc.border_opa = LV_OPA_TRANSP;
            }

            lv_area_t cell;
            cell.x1 = grid_x0 + col * g.step_x;
            cell.y1 = grid_y0 + row * g.step_y;
            cell.x2 = cell.x1 + g.cell_w - 1;
            cell.y2 = cell.y1 + g.cell_h - 1;
            lv_draw_rect(layer, &dsc, &cell);
        }
    }
}

static void heatmap_clicked_cb(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target(e);
    lv_indev_t *indev = lv_indev_active();
    if (obj == NULL || indev == NULL || !s_gh_view.valid) {
        return;
    }

    lv_point_t pt;
    lv_indev_get_point(indev, &pt);

    lv_area_t coords;
    lv_obj_get_coords(obj, &coords);

    const hm_geom_t g = current_hm_geom();
    const int32_t rx = pt.x - (coords.x1 + HM_LEFT_AXIS_W + g.grid_x_ofs);
    const int32_t ry = pt.y - (coords.y1 + HM_MONTH_H);
    if (rx < -4 || ry < -4 || rx > g.grid_w + 4 || ry > HM_CELLS_H + 4) {
        return;
    }

    int col = (rx < 0) ? 0 : (int)((rx + g.gap_x / 2) / g.step_x);
    int row = (ry < 0) ? 0 : (int)((ry + g.gap_y / 2) / g.step_y);
    if (col < 0) col = 0;
    if (col >= g.cols) col = g.cols - 1;
    if (row < 0) row = 0;
    if (row >= HM_ROWS) row = HM_ROWS - 1;

    const int16_t idx = s_grid_day_idx[col][row];
    if (idx < 0 || idx >= (int16_t)s_gh_view.day_count) {
        return;
    }

    s_selected_day_idx = idx;
    update_selected_detail_label();
    lv_obj_invalidate(obj);
}

static void rebuild_heatmap_grid(void)
{
    for (int c = 0; c < HM_MAX_COLS; c++) {
        for (int r = 0; r < HM_ROWS; r++) {
            s_grid_day_idx[c][r] = -1;
        }
    }

    if (!s_gh_view.valid || s_gh_view.day_count == 0) {
        s_selected_day_idx = -1;
        return;
    }

    const hm_geom_t g = current_hm_geom();
    const int last_idx = (int)s_gh_view.day_count - 1;
    const int last_wday = day_of_week_ymd(s_gh_view.yyyymmdd[last_idx]);
    const int last_pos = (g.cols - 1) * HM_ROWS + last_wday;

    for (int i = 0; i <= last_idx; i++) {
        const int delta = last_idx - i;
        const int pos = last_pos - delta;
        if (pos < 0 || pos >= g.cols * HM_ROWS) {
            continue;
        }
        s_grid_day_idx[pos / HM_ROWS][pos % HM_ROWS] = (int16_t)i;
    }

    if (s_selected_day_idx < 0 || s_selected_day_idx > last_idx) {
        s_selected_day_idx = (int16_t)last_idx;
    }
}

static void mode_6m_clicked_cb(lv_event_t *e)
{
    (void)e;
    if (!s_full_year) {
        return;
    }
    s_full_year = false;
    update_mode_buttons();
    rebuild_heatmap_grid();
    lv_obj_invalidate(s_heatmap);
}

static void mode_1y_clicked_cb(lv_event_t *e)
{
    (void)e;
    if (s_full_year) {
        return;
    }
    s_full_year = true;
    update_mode_buttons();
    rebuild_heatmap_grid();
    lv_obj_invalidate(s_heatmap);
}

/* ------------------------------------------------------------------------ */
/* Tileview & header tab navigation                                          */
/* ------------------------------------------------------------------------ */

static void tab_gh_clicked_cb(lv_event_t *e)
{
    (void)e;
    if (s_tileview == NULL) {
        return;
    }
    s_active_tile_idx = 0;
    update_tab_buttons();
    lv_tileview_set_tile_by_index(s_tileview, 0, 0, LV_ANIM_ON);
}

static void tab_blog_clicked_cb(lv_event_t *e)
{
    (void)e;
    if (s_tileview == NULL) {
        return;
    }
    s_active_tile_idx = 1;
    update_tab_buttons();
    lv_tileview_set_tile_by_index(s_tileview, 1, 0, LV_ANIM_ON);
}

static void tileview_changed_cb(lv_event_t *e)
{
    (void)e;
    if (s_tileview == NULL) {
        return;
    }
    lv_obj_t *act = lv_tileview_get_tile_active(s_tileview);
    s_active_tile_idx = (act == s_tile_blog) ? 1 : 0;
    update_tab_buttons();
}

/* ------------------------------------------------------------------------ */
/* Blog detail modal overlay                                                 */
/* ------------------------------------------------------------------------ */

static void detail_close(void)
{
    if (s_detail_overlay != NULL) {
        lv_obj_delete(s_detail_overlay);
        s_detail_overlay = NULL;
    }
}

static void detail_close_cb(lv_event_t *e)
{
    (void)e;
    detail_close();
}

static void detail_backdrop_cb(lv_event_t *e)
{
    if (lv_event_get_target(e) == s_detail_overlay) {
        detail_close();
    }
}

static void post_row_clicked_cb(lv_event_t *e)
{
    const size_t idx = (size_t)(intptr_t)lv_event_get_user_data(e);
    if (!s_blog_view.valid || idx >= s_blog_view.post_count) {
        return;
    }

    const site_blog_post_t *p = &s_blog_view.posts[idx];
    detail_close();

    lv_obj_t *ov = lv_obj_create(lv_layer_top());
    if (ov == NULL) {
        return;
    }
    lv_obj_remove_style_all(ov);
    lv_obj_set_size(ov, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(ov, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(ov, LV_OPA_70, 0);
    lv_obj_add_flag(ov, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(ov, detail_backdrop_cb, LV_EVENT_CLICKED, NULL);
    s_detail_overlay = ov;

    lv_obj_t *card = lv_obj_create(ov);
    if (card == NULL) {
        detail_close();
        return;
    }
    lv_obj_remove_style_all(card);
    lv_obj_set_width(card, 600);
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    lv_obj_set_style_max_height(card, 420, 0);
    page_style_surface(card, UI_CARD_RADIUS + 2);
    lv_obj_set_style_border_color(card, UI_COLOR_BORDER_STRONG, 0);
    lv_obj_set_style_pad_all(card, 22, 0);
    lv_obj_set_style_pad_row(card, 12, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(card);

    /* Top meta row */
    lv_obj_t *meta = lv_obj_create(card);
    lv_obj_remove_style_all(meta);
    lv_obj_set_width(meta, LV_PCT(100));
    lv_obj_set_height(meta, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(meta, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(meta, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(meta, 8, 0);
    lv_obj_remove_flag(meta, LV_OBJ_FLAG_SCROLLABLE);

    const bool is_life = (strstr(p->category, "生活") != NULL);
    const lv_color_t cat_col = is_life ? UI_COLOR_SUCCESS : UI_COLOR_ACCENT;
    (void)create_pill(meta, p->category[0] ? p->category : "文章", cat_col, cat_col, NULL);
    if (p->pinned) {
        (void)create_pill(meta, "置顶", UI_COLOR_WARNING, UI_COLOR_WARNING, NULL);
    }

    lv_obj_t *date_lbl = lv_label_create(meta);
    lv_label_set_text(date_lbl, p->date[0] ? p->date : "--");
    lv_obj_set_style_text_font(date_lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(date_lbl, UI_COLOR_TEXT_MUTED, 0);

    /* Full title */
    lv_obj_t *title_lbl = lv_label_create(card);
    lv_label_set_text(title_lbl, p->title);
    lv_obj_set_width(title_lbl, LV_PCT(100));
    lv_label_set_long_mode(title_lbl, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(title_lbl, ui_font(UI_FONT_TITLE), 0);
    lv_obj_set_style_text_color(title_lbl, UI_COLOR_TEXT, 0);

    /* Scrollable description area */
    lv_obj_t *desc_box = lv_obj_create(card);
    lv_obj_remove_style_all(desc_box);
    lv_obj_set_width(desc_box, LV_PCT(100));
    lv_obj_set_height(desc_box, LV_SIZE_CONTENT);
    lv_obj_set_style_max_height(desc_box, 160, 0);
    lv_obj_set_scroll_dir(desc_box, LV_DIR_VER);
    lv_obj_add_flag(desc_box, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *desc_lbl = lv_label_create(desc_box);
    lv_label_set_text(desc_lbl, p->description[0] ? p->description : "暂无摘要");
    lv_obj_set_width(desc_lbl, LV_PCT(100));
    lv_label_set_long_mode(desc_lbl, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(desc_lbl, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(desc_lbl, UI_COLOR_TEXT_SUB, 0);

    if (p->url[0] != '\0') {
        lv_obj_t *url_lbl = lv_label_create(card);
        lv_label_set_text(url_lbl, p->url);
        lv_obj_set_width(url_lbl, LV_PCT(100));
        lv_label_set_long_mode(url_lbl, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_style_text_font(url_lbl, ui_font(UI_FONT_SMALL), 0);
        lv_obj_set_style_text_color(url_lbl, UI_COLOR_ACCENT, 0);
    }

    lv_obj_t *close_btn = lv_button_create(card);
    lv_obj_set_width(close_btn, LV_PCT(100));
    lv_obj_set_height(close_btn, UI_TOUCH_MIN);
    page_style_button(close_btn, UI_COLOR_PRIMARY, UI_COLOR_ON_PRIMARY, true);
    lv_obj_t *close_lbl = lv_label_create(close_btn);
    lv_label_set_text(close_lbl, "关闭");
    lv_obj_set_style_text_font(close_lbl, ui_font(UI_FONT_BODY), 0);
    lv_obj_set_style_text_color(close_lbl, UI_COLOR_ON_PRIMARY, 0);
    lv_obj_center(close_lbl);
    lv_obj_add_event_cb(close_btn, detail_close_cb, LV_EVENT_CLICKED, NULL);
}

/* ------------------------------------------------------------------------ */
/* Data -> UI render                                                         */
/* ------------------------------------------------------------------------ */

static void rebuild_blog_list(void)
{
    if (s_blog_list == NULL) {
        return;
    }
    lv_obj_clean(s_blog_list);

    if (!s_blog_view.valid || s_blog_view.post_count == 0) {
        lv_obj_t *empty = lv_label_create(s_blog_list);
        lv_label_set_text(empty, "暂无文章，联网同步后显示最新动态");
        lv_obj_set_style_text_font(empty, ui_font(UI_FONT_BODY), 0);
        lv_obj_set_style_text_color(empty, UI_COLOR_TEXT_MUTED, 0);
        return;
    }

    for (uint8_t i = 0; i < s_blog_view.post_count && i < SITE_BLOG_MAX_POSTS; i++) {
        const site_blog_post_t *p = &s_blog_view.posts[i];

        lv_obj_t *card = lv_obj_create(s_blog_list);
        if (card == NULL) {
            break;
        }
        lv_obj_remove_style_all(card);
        lv_obj_set_width(card, LV_PCT(100));
        lv_obj_set_height(card, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_color(card, UI_COLOR_PILL_BG, 0);
        lv_obj_set_style_bg_color(card, UI_COLOR_SURFACE_ALT, LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(card, 1, 0);
        lv_obj_set_style_border_color(card, UI_COLOR_BORDER, 0);
        lv_obj_set_style_border_color(card, UI_COLOR_BORDER_STRONG, LV_STATE_PRESSED);
        lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(card, 12, 0);
        lv_obj_set_style_pad_hor(card, 12, 0);
        lv_obj_set_style_pad_ver(card, 10, 0);
        lv_obj_set_style_pad_row(card, 5, 0);
        lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
        lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(card, post_row_clicked_cb, LV_EVENT_SHORT_CLICKED,
                            (void *)(intptr_t)i);

        /* Row 1: Category pill + optional pinned + right-aligned date */
        lv_obj_t *top = lv_obj_create(card);
        lv_obj_remove_style_all(top);
        lv_obj_set_width(top, LV_PCT(100));
        lv_obj_set_height(top, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(top, 6, 0);
        lv_obj_remove_flag(top, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(top, LV_OBJ_FLAG_CLICKABLE);

        const bool is_life = (strstr(p->category, "生活") != NULL);
        const lv_color_t cat_col = is_life ? UI_COLOR_SUCCESS : UI_COLOR_ACCENT;
        (void)create_pill(top, p->category[0] ? p->category : "文章", cat_col, cat_col, NULL);

        if (p->pinned) {
            (void)create_pill(top, "置顶", UI_COLOR_WARNING, UI_COLOR_WARNING, NULL);
        }

        lv_obj_t *sp = lv_obj_create(top);
        lv_obj_remove_style_all(sp);
        lv_obj_set_size(sp, 1, 1);
        lv_obj_set_flex_grow(sp, 1);
        lv_obj_remove_flag(sp, LV_OBJ_FLAG_CLICKABLE);

        lv_obj_t *dt = lv_label_create(top);
        lv_label_set_text(dt, p->date[0] ? p->date : "--");
        lv_obj_set_style_text_font(dt, ui_font(UI_FONT_SMALL), 0);
        lv_obj_set_style_text_color(dt, UI_COLOR_TEXT_MUTED, 0);

        /* Row 2: Title */
        lv_obj_t *ttl = lv_label_create(card);
        lv_label_set_text(ttl, p->title);
        lv_obj_set_width(ttl, LV_PCT(100));
        lv_label_set_long_mode(ttl, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_style_text_font(ttl, ui_font(UI_FONT_BODY), 0);
        lv_obj_set_style_text_color(ttl, UI_COLOR_TEXT, 0);

        /* Row 3: Description preview (max ~2 lines) */
        lv_obj_t *desc = lv_label_create(card);
        lv_label_set_text(desc, p->description[0] ? p->description : "暂无摘要");
        lv_obj_set_width(desc, LV_PCT(100));
        lv_label_set_long_mode(desc, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_style_max_height(desc, 38, 0);
        lv_obj_set_style_text_font(desc, ui_font(UI_FONT_SMALL), 0);
        lv_obj_set_style_text_color(desc, UI_COLOR_TEXT_SUB, 0);
    }
}

static void update_status_badge(bool refreshing, int64_t latest_ts, bool has_any)
{
    if (s_status_label == NULL || s_status_pill == NULL) {
        return;
    }

    char text[32] = "待同步";
    lv_color_t col = UI_COLOR_TEXT_MUTED;

    if (refreshing) {
        strlcpy(text, "同步中...", sizeof(text));
        col = UI_COLOR_WARNING;
    } else if (has_any && latest_ts > 0 && sys_time_synced()) {
        const time_t ts = (time_t)latest_ts;
        struct tm lt;
        if (localtime_r(&ts, &lt) != NULL) {
            snprintf(text, sizeof(text), "%02d-%02d %02d:%02d",
                     lt.tm_mon + 1, lt.tm_mday, lt.tm_hour, lt.tm_min);
            col = UI_COLOR_SUCCESS;
        } else {
            strlcpy(text, "已同步", sizeof(text));
            col = UI_COLOR_SUCCESS;
        }
    } else if (has_any) {
        strlcpy(text, "缓存", sizeof(text));
        col = UI_COLOR_TEXT_SUB;
    }

    lv_label_set_text(s_status_label, text);
    lv_obj_set_style_text_color(s_status_label, col, 0);
    lv_obj_set_style_border_color(s_status_pill, col, 0);
}

static void refresh_avatar_widget(const char *username)
{
    uint16_t w = 0, h = 0;
    const bool has = (site_get_avatar_rgb565(s_avatar_view_buf, sizeof(s_avatar_view_buf), &w, &h) == ESP_OK &&
                      w == SITE_AVATAR_SIZE && h == SITE_AVATAR_SIZE);

    if (has && s_avatar_img != NULL) {
        lv_image_set_src(s_avatar_img, &s_avatar_dsc);
        lv_obj_remove_flag(s_avatar_img, LV_OBJ_FLAG_HIDDEN);
        lv_obj_invalidate(s_avatar_img);
        if (s_avatar_fallback != NULL) {
            lv_obj_add_flag(s_avatar_fallback, LV_OBJ_FLAG_HIDDEN);
        }
    } else {
        if (s_avatar_img != NULL) {
            lv_obj_add_flag(s_avatar_img, LV_OBJ_FLAG_HIDDEN);
        }
        if (s_avatar_fallback != NULL) {
            char init[4];
            make_initials(username, init, sizeof(init));
            lv_label_set_text(s_avatar_fallback, init);
            lv_obj_remove_flag(s_avatar_fallback, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void site_page_refresh(bool force)
{
    if (s_heatmap == NULL) {
        return;
    }

    const uint32_t ver = site_data_version();
    const bool refreshing = site_is_refreshing();

    char dom[96];
    strip_url_scheme(site_get_base_url(), dom, sizeof(dom));
    const char *dom_disp = dom[0] ? dom : "未配置站点";
    if (s_domain_label != NULL && strcmp(lv_label_get_text(s_domain_label), dom_disp) != 0) {
        lv_label_set_text(s_domain_label, dom_disp);
    }

    if (!force && ver == s_rendered_version && refreshing == s_rendered_refreshing) {
        return;
    }

    const bool data_changed = force || (ver != s_rendered_version);
    s_rendered_version = ver;
    s_rendered_refreshing = refreshing;

    if (data_changed) {
        (void)site_get_github(&s_gh_view);
        (void)site_get_blog(&s_blog_view);

        const char *uname = (s_gh_view.valid && s_gh_view.username[0])
                                ? s_gh_view.username
                                : "GitHub";
        refresh_avatar_widget(uname);

        char buf[128];
        if (s_profile_name != NULL) {
            snprintf(buf, sizeof(buf), "@%s", uname);
            lv_label_set_text(s_profile_name, buf);
        }
        if (s_profile_site != NULL) {
            const char *stitle = (s_blog_view.valid && s_blog_view.site_title[0])
                                     ? s_blog_view.site_title
                                     : "个人博客";
            lv_label_set_text(s_profile_site, stitle);
        }

        if (s_gh_view.valid) {
            snprintf(buf, sizeof(buf), "%lu 提交", (unsigned long)s_gh_view.total);
            lv_label_set_text(s_metric_total, buf);

            snprintf(buf, sizeof(buf), "· 连续 %u 天 · 最长 %u 天 · 活跃 %u 天 · 今日 %u",
                     (unsigned)s_gh_view.streak_current,
                     (unsigned)s_gh_view.streak_longest,
                     (unsigned)s_gh_view.active_days,
                     (unsigned)s_gh_view.today_count);
            lv_label_set_text(s_metric_rest, buf);
        } else {
            lv_label_set_text(s_metric_total, "-- 提交");
            lv_label_set_text(s_metric_rest, "· 等待同步 GitHub 统计");
        }

        rebuild_heatmap_grid();
        update_selected_detail_label();
        lv_obj_invalidate(s_heatmap);

        if (s_blog_count_pill != NULL) {
            if (s_blog_view.valid) {
                snprintf(buf, sizeof(buf), "共 %u 篇", (unsigned)s_blog_view.total_posts);
            } else {
                strlcpy(buf, "暂无", sizeof(buf));
            }
            lv_label_set_text(s_blog_count_pill, buf);
        }

        if (s_blog_src_label != NULL && s_blog_src_pill != NULL) {
            if (!s_blog_view.valid) {
                lv_label_set_text(s_blog_src_label, "--");
                lv_obj_set_style_text_color(s_blog_src_label, UI_COLOR_TEXT_MUTED, 0);
                lv_obj_set_style_border_color(s_blog_src_pill, UI_COLOR_BORDER, 0);
            } else if (s_blog_view.from_rss_fallback) {
                lv_label_set_text(s_blog_src_label, "RSS");
                lv_obj_set_style_text_color(s_blog_src_label, UI_COLOR_WARNING, 0);
                lv_obj_set_style_border_color(s_blog_src_pill, UI_COLOR_WARNING, 0);
            } else {
                lv_label_set_text(s_blog_src_label, "JSON");
                lv_obj_set_style_text_color(s_blog_src_label, UI_COLOR_ACCENT, 0);
                lv_obj_set_style_border_color(s_blog_src_pill, UI_COLOR_ACCENT, 0);
            }
        }

        rebuild_blog_list();
    }

    const int64_t latest_ts = (s_gh_view.update_ts > s_blog_view.update_ts)
                                  ? s_gh_view.update_ts
                                  : s_blog_view.update_ts;
    update_status_badge(refreshing, latest_ts, s_gh_view.valid || s_blog_view.valid);
}

/* ------------------------------------------------------------------------ */
/* Button callbacks                                                          */
/* ------------------------------------------------------------------------ */

static void refresh_clicked_cb(lv_event_t *e)
{
    (void)e;
    const esp_err_t err = site_refresh_async();
    if (err == ESP_OK) {
        s_manual_refresh_pending = true;
        ui_toast("正在同步站点动态...");
        site_page_refresh(false);
    } else if (err == ESP_ERR_NOT_FOUND) {
        ui_toast("请先在上位机或 App 配置站点地址");
    } else if (err == ESP_ERR_INVALID_STATE) {
        ui_toast("未连接网络，连网后将自动同步");
    } else {
        ui_toast("同步调度失败：%s", esp_err_to_name(err));
    }
}

/* ------------------------------------------------------------------------ */
/* Tile builders                                                             */
/* ------------------------------------------------------------------------ */

static esp_err_t build_tile_github(lv_obj_t *tile)
{
    lv_obj_t *gh_card = lv_obj_create(tile);
    if (gh_card == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(gh_card);
    lv_obj_set_size(gh_card, LV_PCT(100), LV_PCT(100));
    page_style_surface(gh_card, UI_CARD_RADIUS);
    lv_obj_set_style_pad_hor(gh_card, 12, 0);
    lv_obj_set_style_pad_ver(gh_card, 14, 0);
    lv_obj_set_style_pad_row(gh_card, 12, 0);
    lv_obj_set_flex_flow(gh_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(gh_card, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);
    lv_obj_remove_flag(gh_card, LV_OBJ_FLAG_SCROLLABLE);

    /* 1. Profile Hero bar (62 px) */
    lv_obj_t *prof_row = lv_obj_create(gh_card);
    lv_obj_remove_style_all(prof_row);
    lv_obj_set_width(prof_row, LV_PCT(100));
    lv_obj_set_height(prof_row, 62);
    lv_obj_set_flex_flow(prof_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(prof_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(prof_row, 14, 0);
    lv_obj_remove_flag(prof_row, LV_OBJ_FLAG_SCROLLABLE);

    /* 60x60 circular avatar container */
    lv_obj_t *avatar_box = lv_obj_create(prof_row);
    if (avatar_box == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(avatar_box);
    lv_obj_set_size(avatar_box, SITE_AVATAR_SIZE, SITE_AVATAR_SIZE);
    lv_obj_set_style_radius(avatar_box, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_clip_corner(avatar_box, true, 0);
    lv_obj_set_style_bg_color(avatar_box, lv_color_hex(0x0E4429), 0);
    lv_obj_set_style_bg_opa(avatar_box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(avatar_box, 2, 0);
    lv_obj_set_style_border_color(avatar_box, UI_COLOR_SUCCESS, 0);
    lv_obj_set_style_border_opa(avatar_box, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(avatar_box, 0, 0);
    lv_obj_remove_flag(avatar_box, LV_OBJ_FLAG_SCROLLABLE);

    s_avatar_img = lv_image_create(avatar_box);
    if (s_avatar_img != NULL) {
        lv_obj_set_size(s_avatar_img, SITE_AVATAR_SIZE, SITE_AVATAR_SIZE);
        lv_obj_center(s_avatar_img);
        lv_obj_add_flag(s_avatar_img, LV_OBJ_FLAG_HIDDEN);
    }

    s_avatar_fallback = lv_label_create(avatar_box);
    if (s_avatar_fallback != NULL) {
        lv_label_set_text(s_avatar_fallback, "GH");
        lv_obj_set_style_text_font(s_avatar_fallback, ui_font(UI_FONT_TITLE), 0);
        lv_obj_set_style_text_color(s_avatar_fallback, UI_COLOR_TEXT, 0);
        lv_obj_center(s_avatar_fallback);
    }

    /* Profile middle 2-line info */
    lv_obj_t *prof_info = lv_obj_create(prof_row);
    lv_obj_remove_style_all(prof_info);
    lv_obj_set_flex_grow(prof_info, 1);
    lv_obj_set_height(prof_info, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(prof_info, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(prof_info, 3, 0);
    lv_obj_remove_flag(prof_info, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *name_line = lv_obj_create(prof_info);
    lv_obj_remove_style_all(name_line);
    lv_obj_set_width(name_line, LV_PCT(100));
    lv_obj_set_height(name_line, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(name_line, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(name_line, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(name_line, 10, 0);
    lv_obj_remove_flag(name_line, LV_OBJ_FLAG_SCROLLABLE);

    s_profile_name = lv_label_create(name_line);
    lv_label_set_text(s_profile_name, "@GitHub");
    lv_obj_set_style_text_font(s_profile_name, ui_font(UI_FONT_TITLE), 0);
    lv_obj_set_style_text_color(s_profile_name, UI_COLOR_TEXT, 0);

    s_profile_site = lv_label_create(name_line);
    lv_label_set_text(s_profile_site, "个人博客");
    lv_obj_set_flex_grow(s_profile_site, 1);
    lv_label_set_long_mode(s_profile_site, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(s_profile_site, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_profile_site, UI_COLOR_TEXT_MUTED, 0);

    lv_obj_t *metric_line = lv_obj_create(prof_info);
    lv_obj_remove_style_all(metric_line);
    lv_obj_set_width(metric_line, LV_PCT(100));
    lv_obj_set_height(metric_line, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(metric_line, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(metric_line, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(metric_line, 6, 0);
    lv_obj_remove_flag(metric_line, LV_OBJ_FLAG_SCROLLABLE);

    s_metric_total = lv_label_create(metric_line);
    lv_label_set_text(s_metric_total, "-- 提交");
    lv_obj_set_style_text_font(s_metric_total, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_metric_total, UI_COLOR_SUCCESS, 0);

    s_metric_rest = lv_label_create(metric_line);
    lv_label_set_text(s_metric_rest, "· 等待同步 GitHub 统计");
    lv_obj_set_flex_grow(s_metric_rest, 1);
    lv_label_set_long_mode(s_metric_rest, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(s_metric_rest, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_metric_rest, UI_COLOR_TEXT_SUB, 0);

    /* Right segmented mode toggle: [ 近6月 | 全年 ] */
    lv_obj_t *mode_box = lv_obj_create(prof_row);
    lv_obj_remove_style_all(mode_box);
    lv_obj_set_size(mode_box, LV_SIZE_CONTENT, 38);
    lv_obj_set_style_bg_color(mode_box, UI_COLOR_PILL_BG, 0);
    lv_obj_set_style_bg_opa(mode_box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(mode_box, 1, 0);
    lv_obj_set_style_border_color(mode_box, UI_COLOR_BORDER, 0);
    lv_obj_set_style_border_opa(mode_box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(mode_box, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(mode_box, 3, 0);
    lv_obj_set_style_pad_column(mode_box, 3, 0);
    lv_obj_set_flex_flow(mode_box, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(mode_box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(mode_box, LV_OBJ_FLAG_SCROLLABLE);

    s_btn_6m = lv_button_create(mode_box);
    lv_obj_remove_style_all(s_btn_6m);
    lv_obj_set_size(s_btn_6m, LV_SIZE_CONTENT, 30);
    lv_obj_set_style_radius(s_btn_6m, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(s_btn_6m, 12, 0);
    lv_obj_t *lbl_6m = lv_label_create(s_btn_6m);
    lv_label_set_text(lbl_6m, "近6月");
    lv_obj_set_style_text_font(lbl_6m, ui_font(UI_FONT_SMALL), 0);
    lv_obj_center(lbl_6m);
    lv_obj_add_event_cb(s_btn_6m, mode_6m_clicked_cb, LV_EVENT_CLICKED, NULL);

    s_btn_1y = lv_button_create(mode_box);
    lv_obj_remove_style_all(s_btn_1y);
    lv_obj_set_size(s_btn_1y, LV_SIZE_CONTENT, 30);
    lv_obj_set_style_radius(s_btn_1y, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(s_btn_1y, 12, 0);
    lv_obj_t *lbl_1y = lv_label_create(s_btn_1y);
    lv_label_set_text(lbl_1y, "全年");
    lv_obj_set_style_text_font(lbl_1y, ui_font(UI_FONT_SMALL), 0);
    lv_obj_center(lbl_1y);
    lv_obj_add_event_cb(s_btn_1y, mode_1y_clicked_cb, LV_EVENT_CLICKED, NULL);

    update_mode_buttons();

    /* 2. Single-object custom-drawn large heatmap (20 px month + 186 px grid) */
    s_heatmap = lv_obj_create(gh_card);
    if (s_heatmap == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(s_heatmap);
    lv_obj_set_size(s_heatmap, HM_OBJ_W, HM_OBJ_H);
    lv_obj_remove_flag(s_heatmap, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_heatmap, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_heatmap, heatmap_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(s_heatmap, heatmap_clicked_cb, LV_EVENT_SHORT_CLICKED, NULL);

    /* 3. Bottom detail + color legend + swipe hint (24 px) */
    lv_obj_t *gh_bot = lv_obj_create(gh_card);
    lv_obj_remove_style_all(gh_bot);
    lv_obj_set_width(gh_bot, LV_PCT(100));
    lv_obj_set_height(gh_bot, 24);
    lv_obj_set_flex_flow(gh_bot, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(gh_bot, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(gh_bot, 6, 0);
    lv_obj_set_style_pad_hor(gh_bot, 4, 0);
    lv_obj_remove_flag(gh_bot, LV_OBJ_FLAG_SCROLLABLE);

    s_heatmap_detail = lv_label_create(gh_bot);
    lv_label_set_text(s_heatmap_detail, "点击方格查看当日提交");
    lv_obj_set_flex_grow(s_heatmap_detail, 1);
    lv_label_set_long_mode(s_heatmap_detail, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(s_heatmap_detail, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_heatmap_detail, UI_COLOR_TEXT_SUB, 0);

    lv_obj_t *less_lbl = lv_label_create(gh_bot);
    lv_label_set_text(less_lbl, "少");
    lv_obj_set_style_text_font(less_lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(less_lbl, UI_COLOR_TEXT_MUTED, 0);

    for (uint8_t lvl = 0; lvl <= 4; lvl++) {
        lv_obj_t *sw = lv_obj_create(gh_bot);
        lv_obj_remove_style_all(sw);
        lv_obj_set_size(sw, 13, 13);
        lv_obj_set_style_radius(sw, 3, 0);
        lv_obj_set_style_bg_color(sw, heatmap_level_color(lvl), 0);
        lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, 0);
        lv_obj_remove_flag(sw, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(sw, LV_OBJ_FLAG_CLICKABLE);
    }

    lv_obj_t *more_lbl = lv_label_create(gh_bot);
    lv_label_set_text(more_lbl, "多");
    lv_obj_set_style_text_font(more_lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(more_lbl, UI_COLOR_TEXT_MUTED, 0);

    lv_obj_t *swipe_blog = lv_label_create(gh_bot);
    lv_label_set_text(swipe_blog, "  左滑看博客 ›");
    lv_obj_set_style_text_font(swipe_blog, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(swipe_blog, UI_COLOR_TEXT_MUTED, 0);

    return ESP_OK;
}

static esp_err_t build_tile_blog(lv_obj_t *tile)
{
    lv_obj_t *blog_card = lv_obj_create(tile);
    if (blog_card == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(blog_card);
    lv_obj_set_size(blog_card, LV_PCT(100), LV_PCT(100));
    page_style_surface(blog_card, UI_CARD_RADIUS);
    lv_obj_set_style_pad_hor(blog_card, 18, 0);
    lv_obj_set_style_pad_ver(blog_card, 14, 0);
    lv_obj_set_style_pad_row(blog_card, 10, 0);
    lv_obj_set_flex_flow(blog_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(blog_card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_remove_flag(blog_card, LV_OBJ_FLAG_SCROLLABLE);

    /* 1. Header row */
    lv_obj_t *blog_hdr = lv_obj_create(blog_card);
    lv_obj_remove_style_all(blog_hdr);
    lv_obj_set_width(blog_hdr, LV_PCT(100));
    lv_obj_set_height(blog_hdr, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(blog_hdr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(blog_hdr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(blog_hdr, 8, 0);
    lv_obj_remove_flag(blog_hdr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *blog_ttl = lv_label_create(blog_hdr);
    lv_label_set_text(blog_ttl, "博客文章");
    lv_obj_set_style_text_font(blog_ttl, ui_font(UI_FONT_TITLE), 0);
    lv_obj_set_style_text_color(blog_ttl, UI_COLOR_TEXT, 0);

    (void)create_pill(blog_hdr, "暂无", UI_COLOR_BORDER, UI_COLOR_TEXT_SUB, &s_blog_count_pill);

    s_blog_src_pill = create_pill(blog_hdr, "--", UI_COLOR_BORDER, UI_COLOR_TEXT_MUTED,
                                  &s_blog_src_label);

    lv_obj_t *sp = lv_obj_create(blog_hdr);
    lv_obj_remove_style_all(sp);
    lv_obj_set_size(sp, 1, 1);
    lv_obj_set_flex_grow(sp, 1);

    lv_obj_t *swipe_gh = lv_label_create(blog_hdr);
    lv_label_set_text(swipe_gh, "‹ 右滑看热力图");
    lv_obj_set_style_text_font(swipe_gh, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(swipe_gh, UI_COLOR_TEXT_MUTED, 0);

    /* 2. Vertical scrollable card list (chains horizontal drag to lv_tileview) */
    s_blog_list = lv_obj_create(blog_card);
    if (s_blog_list == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(s_blog_list);
    lv_obj_set_width(s_blog_list, LV_PCT(100));
    lv_obj_set_flex_grow(s_blog_list, 1);
    lv_obj_set_flex_flow(s_blog_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_blog_list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(s_blog_list, 8, 0);
    lv_obj_set_style_pad_right(s_blog_list, 4, 0);
    lv_obj_set_scroll_dir(s_blog_list, LV_DIR_VER);
    lv_obj_add_flag(s_blog_list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_blog_list, LV_OBJ_FLAG_SCROLL_CHAIN_HOR);

    return ESP_OK;
}

/* ------------------------------------------------------------------------ */
/* Page creation & lifecycle                                                 */
/* ------------------------------------------------------------------------ */

static esp_err_t site_create(lv_obj_t *parent)
{
    lv_obj_remove_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_row(parent, 10, 0);

    /* ---- 1. Top Header (44 px) ---- */
    lv_obj_t *header = lv_obj_create(parent);
    if (header == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(header);
    lv_obj_set_width(header, LV_PCT(100));
    lv_obj_set_height(header, UI_TOUCH_MIN);
    lv_obj_set_flex_flow(header, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(header, 10, 0);
    lv_obj_remove_flag(header, LV_OBJ_FLAG_SCROLLABLE);

    (void)page_back_button_create(header);

    /* Segmented page tabs: [ 热力图 | 博客 ] */
    lv_obj_t *tab_box = lv_obj_create(header);
    if (tab_box == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(tab_box);
    lv_obj_set_size(tab_box, LV_SIZE_CONTENT, 38);
    lv_obj_set_style_bg_color(tab_box, UI_COLOR_PILL_BG, 0);
    lv_obj_set_style_bg_opa(tab_box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(tab_box, 1, 0);
    lv_obj_set_style_border_color(tab_box, UI_COLOR_BORDER, 0);
    lv_obj_set_style_border_opa(tab_box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(tab_box, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(tab_box, 3, 0);
    lv_obj_set_style_pad_column(tab_box, 3, 0);
    lv_obj_set_flex_flow(tab_box, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(tab_box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(tab_box, LV_OBJ_FLAG_SCROLLABLE);

    s_tab_gh = lv_button_create(tab_box);
    lv_obj_remove_style_all(s_tab_gh);
    lv_obj_set_size(s_tab_gh, LV_SIZE_CONTENT, 30);
    lv_obj_set_style_radius(s_tab_gh, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(s_tab_gh, 14, 0);
    lv_obj_t *tab_gh_lbl = lv_label_create(s_tab_gh);
    lv_label_set_text(tab_gh_lbl, "热力图");
    lv_obj_set_style_text_font(tab_gh_lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_center(tab_gh_lbl);
    lv_obj_add_event_cb(s_tab_gh, tab_gh_clicked_cb, LV_EVENT_CLICKED, NULL);

    s_tab_blog = lv_button_create(tab_box);
    lv_obj_remove_style_all(s_tab_blog);
    lv_obj_set_size(s_tab_blog, LV_SIZE_CONTENT, 30);
    lv_obj_set_style_radius(s_tab_blog, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(s_tab_blog, 14, 0);
    lv_obj_t *tab_blog_lbl = lv_label_create(s_tab_blog);
    lv_label_set_text(tab_blog_lbl, "博客");
    lv_obj_set_style_text_font(tab_blog_lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_center(tab_blog_lbl);
    lv_obj_add_event_cb(s_tab_blog, tab_blog_clicked_cb, LV_EVENT_CLICKED, NULL);

    s_domain_label = lv_label_create(header);
    lv_label_set_text(s_domain_label, "未配置站点");
    lv_obj_set_flex_grow(s_domain_label, 1);
    lv_label_set_long_mode(s_domain_label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(s_domain_label, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(s_domain_label, UI_COLOR_TEXT_MUTED, 0);
    lv_obj_set_style_text_align(s_domain_label, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_pad_right(s_domain_label, 2, 0);

    s_status_pill = create_pill(header, "待同步", UI_COLOR_BORDER, UI_COLOR_TEXT_MUTED,
                                &s_status_label);

    lv_obj_t *refresh_btn = lv_button_create(header);
    if (refresh_btn == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_set_height(refresh_btn, UI_TOUCH_MIN);
    lv_obj_set_width(refresh_btn, LV_SIZE_CONTENT);
    page_style_button(refresh_btn, UI_COLOR_PRIMARY, UI_COLOR_ON_PRIMARY, true);
    lv_obj_set_style_pad_hor(refresh_btn, 18, 0);
    lv_obj_t *refresh_lbl = lv_label_create(refresh_btn);
    lv_label_set_text(refresh_lbl, "刷新");
    lv_obj_set_style_text_font(refresh_lbl, ui_font(UI_FONT_SMALL), 0);
    lv_obj_set_style_text_color(refresh_lbl, UI_COLOR_ON_PRIMARY, 0);
    lv_obj_center(refresh_lbl);
    lv_obj_add_event_cb(refresh_btn, refresh_clicked_cb, LV_EVENT_CLICKED, NULL);

    /* ---- 2. Horizontal-Swipe Dual-Tile Container (772x354 px) ---- */
    s_tileview = lv_tileview_create(parent);
    if (s_tileview == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_set_width(s_tileview, LV_PCT(100));
    lv_obj_set_flex_grow(s_tileview, 1);
    lv_obj_set_style_bg_opa(s_tileview, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_tileview, 0, 0);
    lv_obj_set_style_pad_all(s_tileview, 0, 0);
    lv_obj_set_scrollbar_mode(s_tileview, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(s_tileview, tileview_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);

    s_tile_gh = lv_tileview_add_tile(s_tileview, 0, 0, LV_DIR_RIGHT);
    s_tile_blog = lv_tileview_add_tile(s_tileview, 1, 0, LV_DIR_LEFT);
    if (s_tile_gh == NULL || s_tile_blog == NULL) {
        return ESP_ERR_NO_MEM;
    }

    lv_obj_set_style_bg_opa(s_tile_gh, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_tile_gh, 0, 0);
    lv_obj_set_style_pad_all(s_tile_gh, 0, 0);
    lv_obj_remove_flag(s_tile_gh, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_set_style_bg_opa(s_tile_blog, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_tile_blog, 0, 0);
    lv_obj_set_style_pad_all(s_tile_blog, 0, 0);
    lv_obj_remove_flag(s_tile_blog, LV_OBJ_FLAG_SCROLLABLE);

    esp_err_t err = build_tile_github(s_tile_gh);
    if (err != ESP_OK) {
        return err;
    }
    err = build_tile_blog(s_tile_blog);
    if (err != ESP_OK) {
        return err;
    }

    lv_tileview_set_tile_by_index(s_tileview, s_active_tile_idx, 0, LV_ANIM_OFF);
    update_tab_buttons();

    s_rendered_version = 0;
    site_page_refresh(true);

    (void)ui_event_bind(SITE_EVENT, SITE_EVENT_UPDATED, UI_PAGE_SITE, 0);
    (void)ui_event_bind(SITE_EVENT, SITE_EVENT_REFRESH_FAILED, UI_PAGE_SITE, sizeof(esp_err_t));

    SYS_LOGD(TAG, "site page built (lv_tileview 2-page: 60px avatar + 22px heatmap | blog cards)");
    return ESP_OK;
}

static esp_err_t site_on_show(void)
{
    if (s_tileview != NULL) {
        lv_tileview_set_tile_by_index(s_tileview, s_active_tile_idx, 0, LV_ANIM_OFF);
        update_tab_buttons();
    }
    site_page_refresh(true);
    return ESP_OK;
}

static esp_err_t site_on_hide(void)
{
    detail_close();
    if (s_blog_list != NULL) {
        lv_obj_clean(s_blog_list);
    }
    s_rendered_version = 0;
    return ESP_OK;
}

static esp_err_t site_on_event(int32_t event_id, void *data)
{
    if (event_id == SITE_EVENT_REFRESH_FAILED) {
        esp_err_t err = ESP_FAIL;
        if (data != NULL) {
            memcpy(&err, data, sizeof(err));
        }
        if (s_manual_refresh_pending) {
            s_manual_refresh_pending = false;
            ui_toast("同步失败(%s)", esp_err_to_name(err));
        }
        site_page_refresh(false);
        return ESP_OK;
    }

    if (event_id == SITE_EVENT_UPDATED) {
        if (s_manual_refresh_pending) {
            s_manual_refresh_pending = false;
            ui_toast("站点动态已更新");
        }
        site_page_refresh(false);
    }
    return ESP_OK;
}

const ui_page_t page_site = {
    .id = UI_PAGE_SITE,
    .name = "site",
    .create = site_create,
    .on_show = site_on_show,
    .on_hide = site_on_hide,
    .on_event = site_on_event,
};
