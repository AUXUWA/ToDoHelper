/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file word_ssp.c
 * @brief SSP-MMC review scheduler: DHP memory model + optimal-interval policy
 *        table with differentiated fuzzy gentle decay.
 */

#include "word_ssp.h"

#include <math.h>

#define SSP_BASE        1.05f
#define SSP_MIN_INDEX  (-30)
#define SSP_INDEX_LEN   152

#include "word_ssp_policy.inc"

static float start_halflife(uint8_t difficulty)
{
    float p = 0.925f - 0.05f * difficulty;
    if (p < 0.025f) {
        p = 0.025f;
    }
    return -1.0f / log2f(p);
}

static int halflife_index(float halflife_days)
{
    if (halflife_days <= 0.0f) {
        halflife_days = 0.01f;
    }
    int index = (int)(logf(halflife_days) / logf(SSP_BASE) + 0.5f) - SSP_MIN_INDEX;
    if (index < 0) {
        index = 0;
    }
    if (index >= SSP_INDEX_LEN) {
        index = SSP_INDEX_LEN - 1;
    }
    return index;
}

static uint8_t clamp_d(int d)
{
    if (d < WORD_SSP_D_MIN) {
        return WORD_SSP_D_MIN;
    }
    if (d > WORD_SSP_D_MAX) {
        return WORD_SSP_D_MAX;
    }
    return (uint8_t)d;
}

void word_ssp_review(uint8_t *difficulty, float *halflife_days,
                     word_ssp_grade_t grade, float elapsed_days)
{
    if (difficulty == NULL || halflife_days == NULL) {
        return;
    }
    if (*difficulty < WORD_SSP_D_MIN || *difficulty > WORD_SSP_D_MAX) {
        *difficulty = WORD_SSP_D_DEFAULT;
    }

    /* First ever review (or reset): seed from difficulty alone. */
    if (*halflife_days <= 0.0f || elapsed_days <= 0.0f) {
        *halflife_days = start_halflife(*difficulty);
        if (grade == WORD_SSP_UNKNOWN) {
            *difficulty = clamp_d((int)*difficulty + 2);
        } else if (grade == WORD_SSP_FUZZY) {
            *difficulty = clamp_d((int)*difficulty + 1);
            *halflife_days *= 0.7f;
            if (*halflife_days < 0.5f) {
                *halflife_days = 0.5f;
            }
        }
        return;
    }

    if (elapsed_days > 365.0f) {
        elapsed_days = 365.0f;
    }

    float p = exp2f(-elapsed_days / *halflife_days);
    if (p < 0.02f) {
        p = 0.02f;
    }
    if (p > 0.98f) {
        p = 0.98f;
    }

    if (grade == WORD_SSP_KNOWN) {
        *halflife_days *= 1.0f + expf(3.81f) * powf(*difficulty, -0.534f) *
                              powf(*halflife_days, -0.127f) * powf(1.0f - p, 0.97f);
    } else if (grade == WORD_SSP_FUZZY) {
        /* Gentle decay: keeps mastered words from collapsing back to day 1. */
        *halflife_days *= 0.7f;
        if (*halflife_days < 0.5f) {
            *halflife_days = 0.5f;
        }
        *difficulty = clamp_d((int)*difficulty + 1);
    } else {
        *halflife_days = expf(-0.041f) * powf(*difficulty, -0.041f) *
                         powf(*halflife_days, 0.377f) * powf(1.0f - p, -0.227f);
        *difficulty = clamp_d((int)*difficulty + 2);
    }

    if (*halflife_days < 0.01f) {
        *halflife_days = 0.01f;
    }
    if (*halflife_days > 400.0f) {
        *halflife_days = 400.0f;
    }
}

int32_t word_ssp_next_interval_days(uint8_t difficulty, float halflife_days)
{
    if (difficulty < WORD_SSP_D_MIN || difficulty > WORD_SSP_D_MAX) {
        difficulty = WORD_SSP_D_DEFAULT;
    }
    if (halflife_days <= 0.0f) {
        halflife_days = start_halflife(difficulty);
    }
    const int16_t days =
        ssp_policy[difficulty - WORD_SSP_D_MIN][halflife_index(halflife_days)];
    return (days > 0) ? days : 1;
}
