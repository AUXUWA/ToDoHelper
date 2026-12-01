/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file weather_service.h
 * @brief FR3: weather for a manually selected city.
 *
 * Everything here comes from a network API - the board has **no** temperature
 * sensor and **no** GPS (requirements FR3 / 4), so:
 *   - the city is set manually (the only P0 path);
 *   - offline means "show the last cached reading", never a blank page.
 *
 * The provider is pluggable. The default is **Open-Meteo**, which needs no API
 * key, so the feature works out of the box; `weather_key` in NVS is reserved
 * for providers that do (HeFeng / OpenWeather), see docs/API.md.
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

ESP_EVENT_DECLARE_BASE(WEATHER_EVENT);

typedef enum {
    WEATHER_EVENT_UPDATED = 0,   /**< no payload: read weather_get() */
    WEATHER_EVENT_REFRESH_FAILED /**< payload: esp_err_t */
} weather_event_id_t;

#define WEATHER_FORECAST_DAYS 4

typedef struct {
    char date[12];          /**< "YYYY-MM-DD" */
    float temp_min;
    float temp_max;
    int weather_code;
    int precip_prob;        /**< 0..100 %, -1 if unknown */
    char condition[32];
} weather_forecast_day_t;

/** Field names follow docs/TODOHELPER_REQUIREMENTS.md 7.4. */
typedef struct {
    char city[64];
    double lat;
    double lon;
    float temp;
    float feels_like;
    int humidity;
    char condition[64];
    char icon[24];          /**< resource base name of the mmap'd icon, e.g. "w_sunny" */
    int weather_code;       /**< raw provider code, for debugging */
    int64_t update_ts;      /**< Unix seconds of the reading */
    bool valid;             /**< a reading (fresh or cached) is available */
    weather_forecast_day_t forecast[WEATHER_FORECAST_DAYS];
    uint8_t forecast_count;
} weather_data_t;

/** @brief Build a short Chinese dressing / umbrella tip from @p w. */
void weather_advice_text(const weather_data_t *w, char *out, size_t len);

/** Default refresh period (requirement FR3: 15 minutes). */
#define WEATHER_DEFAULT_INTERVAL_S 900
/** Readings older than this are flagged as stale in the HTTP API. */
#define WEATHER_STALE_AFTER_S (2 * WEATHER_DEFAULT_INTERVAL_S)

/** Name of the default, key-less provider. */
#define WEATHER_PROVIDER_DEFAULT "open-meteo"

/**
 * @brief Load the cache and start the refresh worker + periodic timer.
 *
 * Never fails because of the network: an unreachable API only means
 * WEATHER_EVENT_REFRESH_FAILED and the cached reading stays visible.
 */
esp_err_t weather_service_init(void);

/**
 * @brief Trigger a refresh and wait for it (up to ~15 s).
 *
 * @return ESP_ERR_INVALID_STATE when offline, ESP_ERR_NOT_FOUND when no city
 *         has been chosen yet, ESP_ERR_TIMEOUT when the request took too long.
 */
esp_err_t weather_refresh(void);

/** @brief Trigger a refresh without waiting; the result arrives as an event. */
esp_err_t weather_refresh_async(void);

/** @brief Last known reading (fresh or cached). */
esp_err_t weather_get(weather_data_t *out);

/** @brief Persist and adopt @p city, then refresh in the background. */
esp_err_t weather_set_city(const char *city);

/** @brief Currently configured city, "" when unset. */
const char *weather_get_city(void);

/* ------------------------------------------------------------------------ */
/* Location (FR3 priority list)                                              */
/* ------------------------------------------------------------------------ */

/**
 * @brief Set the coordinates directly and adopt @p label as the display name.
 *
 * This is the shared entry point for IP geolocation and for callers that already
 * know where they are. It overrides a manually chosen city, so the settings page
 * warns before calling it.
 */
esp_err_t weather_set_location(double lat, double lon, const char *label);

/**
 * @brief Resolve the location from the public IP address (FR3 priority 2).
 *
 * Manual city selection stays priority 1 and is never overwritten silently: this
 * only runs when the caller asks for it, or once at boot when no city is stored.
 *
 * Blocking (one HTTP request); the HTTP API and the refresh worker are the
 * intended callers.
 */
esp_err_t weather_detect_location(void);

/**
 * @brief Resolve the location from the public IP address, without blocking.
 *
 * The request is handed to the weather worker (DNS + TLS + one HTTP request,
 * up to 12 s), so the caller returns immediately. This is the entry point a
 * UI callback must use: calling the blocking weather_detect_location() from
 * an LVGL event callback freezes the whole interface (AGENT.md 9.0.1.1).
 *
 * The outcome comes back as an event: WEATHER_EVENT_UPDATED when the new
 * reading is in place, WEATHER_EVENT_REFRESH_FAILED (payload: esp_err_t)
 * when it did not work out. The caller does not have to wait for either.
 */
esp_err_t weather_detect_location_async(void);

/** @brief Geolocation endpoint used by weather_detect_location(). */
const char *weather_get_geo_endpoint(void);

/** @brief Override the geolocation endpoint (must answer city/latitude/longitude). */
esp_err_t weather_set_geo_endpoint(const char *url);

/** @brief Load the reading stored in cache/weather.json. */
esp_err_t weather_load_cache(void);

/** @brief Store the current reading in cache/weather.json. */
esp_err_t weather_save_cache(void);

/** @brief Selected provider name. */
const char *weather_get_provider(void);

/** @brief Select a provider by name and persist it. */
esp_err_t weather_set_provider(const char *name);

/** @brief Refresh period in seconds. */
uint32_t weather_get_interval_s(void);

/** @brief Change the refresh period (seconds), clamped to a sane range. */
esp_err_t weather_set_interval_s(uint32_t seconds);

/** @brief Store the provider API key (never returned by any API). */
esp_err_t weather_set_api_key(const char *key);

/** @brief True when an API key is configured (the key itself is never exposed). */
bool weather_has_api_key(void);

/** @brief Publish /api/v1/weather* routes (requirement 8.4). */
esp_err_t weather_service_register_http(void);

#ifdef __cplusplus
}
#endif
