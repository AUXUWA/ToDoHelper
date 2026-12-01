/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "weather_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"

#include "sys_utils.h"

static const char *TAG = "weather_om";

/** Open-Meteo needs no API key at all, which keeps FR3 usable out of the box. */
#define OPEN_METEO_GEOCODE "https://geocoding-api.open-meteo.com/v1/search"
#define OPEN_METEO_FORECAST "https://api.open-meteo.com/v1/forecast"

/* ------------------------------------------------------------------------ */
/* Geocoding                                                                 */
/* ------------------------------------------------------------------------ */

static esp_err_t open_meteo_geocode(const char *city, double *lat, double *lon,
                                    char *label, size_t label_len)
{
    if (city == NULL || lat == NULL || lon == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    char encoded[192];
    esp_err_t err = weather_url_encode(city, encoded, sizeof(encoded));
    if (err != ESP_OK) {
        return err;
    }

    char url[320];
    snprintf(url, sizeof(url), "%s?name=%s&count=1&language=zh&format=json",
             OPEN_METEO_GEOCODE, encoded);

    char *body = NULL;
    err = weather_http_get_json(url, &body);
    if (err != ESP_OK) {
        SYS_LOGW(TAG, "geocoding request failed: %s", esp_err_to_name(err));
        return err;
    }

    cJSON *root = cJSON_Parse(body);
    free(body);
    if (root == NULL) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    const cJSON *results = cJSON_GetObjectItemCaseSensitive(root, "results");
    if (!cJSON_IsArray(results) || cJSON_GetArraySize(results) == 0) {
        cJSON_Delete(root);
        SYS_LOGW(TAG, "city '%s' not found", city);
        return ESP_ERR_NOT_FOUND;
    }

    const cJSON *first = cJSON_GetArrayItem(results, 0);
    const cJSON *lat_item = cJSON_GetObjectItemCaseSensitive(first, "latitude");
    const cJSON *lon_item = cJSON_GetObjectItemCaseSensitive(first, "longitude");
    if (!cJSON_IsNumber(lat_item) || !cJSON_IsNumber(lon_item)) {
        cJSON_Delete(root);
        return ESP_ERR_INVALID_RESPONSE;
    }

    *lat = lat_item->valuedouble;
    *lon = lon_item->valuedouble;

    if (label != NULL && label_len > 0) {
        /* Prefer "name, admin1" when the provider supplies a region. */
        const cJSON *name = cJSON_GetObjectItemCaseSensitive(first, "name");
        const cJSON *admin = cJSON_GetObjectItemCaseSensitive(first, "admin1");
        const char *name_str = cJSON_IsString(name) ? name->valuestring : city;
        if (cJSON_IsString(admin) && admin->valuestring[0] != '\0') {
            snprintf(label, label_len, "%s, %s", name_str, admin->valuestring);
        } else {
            strlcpy(label, name_str, label_len);
        }
    }

    cJSON_Delete(root);
    SYS_LOGI(TAG, "'%s' -> %.4f, %.4f", city, *lat, *lon);
    return ESP_OK;
}

/* ------------------------------------------------------------------------ */
/* Forecast                                                                  */
/* ------------------------------------------------------------------------ */

static esp_err_t open_meteo_fetch(double lat, double lon, weather_data_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    char url[512];
    snprintf(url, sizeof(url),
             "%s?latitude=%.4f&longitude=%.4f"
             "&current=temperature_2m,relative_humidity_2m,apparent_temperature,weather_code"
             "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max"
             "&forecast_days=%d&timezone=auto",
             OPEN_METEO_FORECAST, lat, lon, WEATHER_FORECAST_DAYS);

    char *body = NULL;
    esp_err_t err = weather_http_get_json(url, &body);
    if (err != ESP_OK) {
        return err;
    }

    cJSON *root = cJSON_Parse(body);
    free(body);
    if (root == NULL) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    const cJSON *current = cJSON_GetObjectItemCaseSensitive(root, "current");
    if (!cJSON_IsObject(current)) {
        cJSON_Delete(root);
        return ESP_ERR_INVALID_RESPONSE;
    }

    const cJSON *temp = cJSON_GetObjectItemCaseSensitive(current, "temperature_2m");
    const cJSON *feels = cJSON_GetObjectItemCaseSensitive(current, "apparent_temperature");
    const cJSON *humidity = cJSON_GetObjectItemCaseSensitive(current, "relative_humidity_2m");
    const cJSON *code = cJSON_GetObjectItemCaseSensitive(current, "weather_code");

    if (!cJSON_IsNumber(temp)) {
        cJSON_Delete(root);
        return ESP_ERR_INVALID_RESPONSE;
    }

    out->lat = lat;
    out->lon = lon;
    out->temp = (float)temp->valuedouble;
    out->feels_like = cJSON_IsNumber(feels) ? (float)feels->valuedouble : out->temp;
    out->humidity = cJSON_IsNumber(humidity) ? (int)humidity->valuedouble : 0;
    out->weather_code = cJSON_IsNumber(code) ? (int)code->valuedouble : -1;
    out->update_ts = sys_time_ts();
    out->valid = true;

    weather_wmo_to_condition(out->weather_code, out->condition, sizeof(out->condition),
                             out->icon, sizeof(out->icon));

    out->forecast_count = 0;
    const cJSON *daily = cJSON_GetObjectItemCaseSensitive(root, "daily");
    if (cJSON_IsObject(daily)) {
        const cJSON *times = cJSON_GetObjectItemCaseSensitive(daily, "time");
        const cJSON *codes = cJSON_GetObjectItemCaseSensitive(daily, "weather_code");
        const cJSON *tmaxs = cJSON_GetObjectItemCaseSensitive(daily, "temperature_2m_max");
        const cJSON *tmins = cJSON_GetObjectItemCaseSensitive(daily, "temperature_2m_min");
        const cJSON *precs = cJSON_GetObjectItemCaseSensitive(daily, "precipitation_probability_max");
        if (cJSON_IsArray(times) && cJSON_IsArray(tmaxs) && cJSON_IsArray(tmins)) {
            const int n = cJSON_GetArraySize(times);
            for (int i = 0; i < n && out->forecast_count < WEATHER_FORECAST_DAYS; i++) {
                const cJSON *d_str = cJSON_GetArrayItem(times, i);
                const cJSON *hi = cJSON_GetArrayItem(tmaxs, i);
                const cJSON *lo = cJSON_GetArrayItem(tmins, i);
                const cJSON *wc = cJSON_IsArray(codes) ? cJSON_GetArrayItem(codes, i) : NULL;
                const cJSON *pp = cJSON_IsArray(precs) ? cJSON_GetArrayItem(precs, i) : NULL;
                if (!cJSON_IsString(d_str) || !cJSON_IsNumber(hi) || !cJSON_IsNumber(lo)) {
                    continue;
                }
                weather_forecast_day_t *day = &out->forecast[out->forecast_count++];
                memset(day, 0, sizeof(*day));
                strlcpy(day->date, d_str->valuestring, sizeof(day->date));
                day->temp_max = (float)hi->valuedouble;
                day->temp_min = (float)lo->valuedouble;
                day->weather_code = cJSON_IsNumber(wc) ? (int)wc->valuedouble : -1;
                day->precip_prob = cJSON_IsNumber(pp) ? (int)pp->valuedouble : -1;
                char tmp_icon[24];
                weather_wmo_to_condition(day->weather_code, day->condition, sizeof(day->condition),
                                         tmp_icon, sizeof(tmp_icon));
            }
        }
    }

    cJSON_Delete(root);

    SYS_LOGI(TAG, "%.1f C, feels %.1f C, %d%%, '%s' (code %d)",
             (double)out->temp, (double)out->feels_like, out->humidity,
             out->condition, out->weather_code);
    return ESP_OK;
}

const weather_provider_t weather_provider_open_meteo = {
    .name = "open-meteo",
    .needs_api_key = false,
    .geocode = open_meteo_geocode,
    .fetch = open_meteo_fetch,
};
