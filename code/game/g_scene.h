// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_math.h"
#include <stdint.h>

/** A tick count split into hours, minutes, seconds and tenths of a second. */
typedef struct {
    int minutes, seconds, tenths, hours;
} GameTime;

void dfs_addLights(uint32_t *lights, int32_t *count, uint32_t base, int number);
GameTime dfs_gameTime(int ticks, int rate);
