/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stddef.h>

#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Build a compact Chinese live device context block (time, weather,
 *        todos, focus timer, word streak) to append to the system prompt.
 */
void ai_tools_build_context(char *out, size_t len);

/**
 * @brief Build the OpenAI/DeepSeek-compatible `tools` JSON array.
 *        Caller owns the returned cJSON array.
 */
cJSON *ai_tools_schema(void);

/**
 * @brief Execute one whitelisted local tool call and write a compact JSON
 *        result string into @p result_out.
 */
void ai_tools_execute(const char *name, const char *args_json,
                      char *result_out, size_t result_len);

#ifdef __cplusplus
}
#endif
