/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file sys_keys.h
 * @brief Every NVS key name used in the project.
 *
 * Components must use these macros instead of raw string literals so that key
 * names stay in one place. Adding a key means: add it here, register it in
 * docs/API.md, and add a row to docs/TODOHELPER_REQUIREMENTS.md 9.1.
 *
 * NOTE: NVS limits key names to 15 characters (NVS_KEY_NAME_MAX_SIZE - 1).
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#ifndef CONFIG_TODOHELPER_NVS_NAMESPACE
#define CONFIG_TODOHELPER_NVS_NAMESPACE "todohelper"
#endif

/** NVS namespace shared by the whole project. */
#define SYS_NVS_NAMESPACE      CONFIG_TODOHELPER_NVS_NAMESPACE

/* ---- WiFi (FR1) ---- */
#define SYS_KEY_WIFI_SSID      "wifi_ssid"
#define SYS_KEY_WIFI_PASS      "wifi_pass"
#define SYS_KEY_WIFI_AUTO      "wifi_auto"
/* Optional static address for the station: empty = DHCP. */
#define SYS_KEY_WIFI_IP        "wifi_ip"
/* The gateway / netmask of the last DHCP lease, so a static address can use
 * the same network parameters without asking the user for all three. */
#define SYS_KEY_WIFI_GW        "wifi_gw"
#define SYS_KEY_WIFI_MASK      "wifi_mask"
/* The DNS server of the last DHCP lease. With a static address the DHCP
 * client is stopped, so nothing else would tell lwIP where to resolve names
 * - and a device that cannot resolve names cannot reach an NTP server,
 * so its clock would never sync. */
#define SYS_KEY_WIFI_DNS       "wifi_dns"

/* ---- Locale / time (FR3, FR4) ---- */
#define SYS_KEY_TZ             "tz"
#define SYS_KEY_CITY           "city"
#define SYS_KEY_CITY_LAT       "city_lat"
#define SYS_KEY_CITY_LON       "city_lon"
#define SYS_KEY_NTP_SERVER     "ntp_server"
#define SYS_KEY_WEATHER_KEY    "weather_key"
#define SYS_KEY_WEATHER_PROV   "weather_prov"
#define SYS_KEY_WEATHER_INT    "weather_int"
#define SYS_KEY_GEO_URL        "geo_url"

/* ---- Device / UI ---- */
#define SYS_KEY_BRIGHTNESS     "brightness"
#define SYS_KEY_IDLE_TIMEOUT   "idle_timeout"
#define SYS_KEY_IDLE_BRIGHT    "idle_bright"
/**
 * One-shot migration marker for the idle-brightness default change (v1.2.0).
 *
 * The default went 20 -> 100 so the idle eyes stay pure white. A previously saved
 * value would win over the new default, so app_main clears the old key once and
 * sets this flag; the settings slider writes `idle_bright` again if the user wants
 * dimming. Remove together with the migration block in main/app_main.c.
 */
#define SYS_KEY_BRIGHT_MIGRATED "brt_migr"
#define SYS_KEY_FIRST_BOOT     "first_boot"
#define SYS_KEY_LANGUAGE       "language"
#define SYS_KEY_SHOW_TELEMETRY "ui_telem"
#define SYS_KEY_CLOCK_SECONDS  "ui_clk_sec"

/* ---- Idle Face (FR6 upgrade) ---- */
#define SYS_KEY_IDLE_STYLE     "idle_style"
#define SYS_KEY_IDLE_THEME     "idle_theme"
#define SYS_KEY_IDLE_INFO      "idle_info"
#define SYS_KEY_IDLE_TOUCH     "idle_touch"
#define SYS_KEY_IDLE_MOOD      "idle_mood"
#define SYS_KEY_IDLE_VOICE     "idle_voice"
#define SYS_KEY_IDLE_HIDE_TIME "idle_notime"

/* ---- Night mode (auto-dim & quiet hours) ---- */
#define SYS_KEY_NIGHT_EN       "night_en"
#define SYS_KEY_NIGHT_START    "night_start"
#define SYS_KEY_NIGHT_END      "night_end"
#define SYS_KEY_NIGHT_BRT      "night_brt"

/* ---- Focus / Pomodoro timer ---- */
#define SYS_KEY_FOCUS_WORK     "focus_work"
#define SYS_KEY_FOCUS_BREAK    "focus_brk"
#define SYS_KEY_FOCUS_DAY      "focus_day"
#define SYS_KEY_FOCUS_CNT      "focus_cnt"
#define SYS_KEY_FOCUS_MIN      "focus_min"
#define SYS_KEY_FOCUS_TOT      "focus_tot"

/* ---- Words (FR5: self-maintained SD wordbooks + SSP-MMC) ---- */
#define SYS_KEY_WORD_DAILY     "word_daily"
#define SYS_KEY_WORD_REV_MAX   "word_rev_max"
#define SYS_KEY_WORD_BOOK      "word_book"
#define SYS_KEY_WORD_STREAK    "word_streak"
#define SYS_KEY_WORD_LASTDAY   "word_lday"
#define SYS_KEY_WORD_TDATE     "word_tday"
#define SYS_KEY_WORD_TCOUNT    "word_tcnt"

/* ---- Sync / HTTP / Cloud Relay (FR2, 8.8) ---- */
#define SYS_KEY_SYNC_ENABLED   "sync_enabled"
#define SYS_KEY_AUTH_TOKEN     "auth_token"
#define SYS_KEY_HTTP_PORT      "http_port"
#define SYS_KEY_MDNS_ENABLED   "mdns_enabled"
#define SYS_KEY_RELAY_URL      "relay_url"
#define SYS_KEY_RELAY_KEY      "relay_key"

/* ---- AI (FR7, P2) ---- */
#define SYS_KEY_AI_API_KEY     "ai_api_key"
#define SYS_KEY_AI_MODEL       "ai_model"
#define SYS_KEY_AI_PROMPT      "ai_prompt"
#define SYS_KEY_AI_ROUNDS      "ai_rounds"
#define SYS_KEY_AI_SAVE_HIST   "ai_save_hist"
#define SYS_KEY_VOICE_WAKE     "voice_wake"
#define SYS_KEY_TTS_ENABLED    "tts_enabled"
#define SYS_KEY_ASR_URL        "asr_url"
#define SYS_KEY_TTS_URL        "tts_url"

/* ---- Personal Site / Blog + GitHub ---- */
#define SYS_KEY_SITE_URL       "site_url"

#ifdef __cplusplus
}
#endif
