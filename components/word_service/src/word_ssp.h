/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file word_ssp.h
 * @brief SSP-MMC scheduling primitives with 3-grade (unknown/fuzzy/known) support.
 *
 * Memory state per word is (difficulty, halflife_days). halflife_days == 0
 * means "never reviewed with this model"; the first review seeds it from the
 * difficulty alone. Core DHP & optimal interval policy come from SSP-MMC (MIT).
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WORD_SSP_D_MIN     1
#define WORD_SSP_D_MAX     18
#define WORD_SSP_D_DEFAULT 5

typedef enum {
    WORD_SSP_UNKNOWN = 0,
    WORD_SSP_FUZZY   = 1,
    WORD_SSP_KNOWN   = 2,
} word_ssp_grade_t;

/**
 * @brief Apply one review to the memory state.
 *
 * - WORD_SSP_KNOWN:   standard SSP-MMC recall growth.
 * - WORD_SSP_FUZZY:   gentle decay (halflife *= 0.7, difficulty += 1).
 * - WORD_SSP_UNKNOWN: standard SSP-MMC lapse decay (difficulty += 2).
 */
void word_ssp_review(uint8_t *difficulty, float *halflife_days,
                     word_ssp_grade_t grade, float elapsed_days);

/** @brief Optimal next review interval for the state, in whole days (>= 1). */
int32_t word_ssp_next_interval_days(uint8_t difficulty, float halflife_days);

#ifdef __cplusplus
}
#endif
