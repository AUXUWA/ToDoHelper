/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file cloud_relay.h
 * @brief Outbound WSS reverse tunnel to self-hosted todo-relay (e.g. relay.example.com),
 *        allowing the Mobile App to control the device from anywhere over 4G/5G
 *        without port forwarding or LAN access.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t cloud_relay_init(void);
bool cloud_relay_is_configured(void);
bool cloud_relay_is_connected(void);
esp_err_t cloud_relay_set_config(const char *url, const char *device_key);

#ifdef __cplusplus
}
#endif
