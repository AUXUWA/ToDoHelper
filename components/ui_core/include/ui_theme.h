/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file ui_theme.h
 * @brief Colours, fonts and metrics shared by every page.
 *
 * Pages must use these instead of literal colours/sizes so the whole UI can be
 * restyled from one place and so touch targets stay >= 44x44 px
 * (docs/TODOHELPER_REQUIREMENTS.md 10.3).
 */

#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Font roles. Implementation and fallback chain: see ui_fonts.c. */
typedef enum {
    UI_FONT_SMALL = 0,   /**< status bar, captions */
    UI_FONT_BODY,        /**< list rows, paragraphs */
    UI_FONT_TITLE,       /**< page titles, card titles */
    UI_FONT_HUGE,        /**< big numbers: temperature, clock */
    UI_FONT_ROLE_MAX,
} ui_font_role_t;

/** Font for a role. Never returns NULL. */
const lv_font_t *ui_font(ui_font_role_t role);

/* ---- Palette (Minimal Dark Gallery / Zinc Monochromatic) --------------- */

#define UI_COLOR_BG            lv_color_hex(0x09090B)  /* deep zinc obsidian canvas */
#define UI_COLOR_SURFACE       lv_color_hex(0x121215)  /* elevated card surface */
#define UI_COLOR_SURFACE_ALT   lv_color_hex(0x1C1C21)  /* pressed / control / pill */
#define UI_COLOR_BORDER        lv_color_hex(0x26262C)  /* 1px structural hairline */
#define UI_COLOR_BORDER_STRONG lv_color_hex(0x3F3F48)  /* pressed / active hairline */
#define UI_COLOR_PILL_BG       lv_color_hex(0x17171C)  /* subtle badge / status pill */
#define UI_COLOR_PRIMARY       lv_color_hex(0xF4F4F5)  /* high-contrast crisp white accent */
#define UI_COLOR_ACCENT        lv_color_hex(0x60A5FA)  /* restrained cool sky highlight */
#define UI_COLOR_SUCCESS       lv_color_hex(0x34D399)  /* refined emerald */
#define UI_COLOR_WARNING       lv_color_hex(0xFBBF24)  /* warm amber */
#define UI_COLOR_DANGER        lv_color_hex(0xF87171)  /* soft coral red */
#define UI_COLOR_TEXT          lv_color_hex(0xFAFAFA)  /* crisp primary white text */
#define UI_COLOR_TEXT_SUB      lv_color_hex(0xA1A1AA)  /* secondary zinc-400 text */
#define UI_COLOR_TEXT_MUTED    lv_color_hex(0x71717A)  /* metadata / caption zinc-500 */
#define UI_COLOR_CHEVRON       lv_color_hex(0x52525B)  /* subtle interactive chevron */
#define UI_COLOR_ON_PRIMARY    lv_color_hex(0x09090B)  /* obsidian text on white CTA */
#define UI_COLOR_IDLE_FG       lv_color_hex(0xFFFFFF)  /* idle eyes are pure white */

/* ---- Metrics ----------------------------------------------------------- */

#define UI_STATUSBAR_HEIGHT    44
#define UI_PAGE_PAD            14
#define UI_PAGE_GAP            12
#define UI_CARD_RADIUS         16
#define UI_CARD_PAD            16
#define UI_TOUCH_MIN           44      /* minimum touch target, requirement 10.3 */
#define UI_BUTTON_HEIGHT       48
#define UI_LIST_ROW_HEIGHT     56

/**
 * @brief Apply the base theme to the active screen (background, default font).
 */
void ui_theme_apply(void);

#ifdef __cplusplus
}
#endif
