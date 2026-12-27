// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_scene.h"
#include "g_util.h"
#include <stddef.h>

/** The most quarter turns a bounds rotation accepts, the light table limit and the byte size of
 * one light. */
enum { kMaxRotation = 3, kMaxLights = 300, kLightBytes = 152 };

/** The key frame tick rate, and the units of the game clock. */
enum {
    kKeyTicksPerSecond = 60,
    kSecondsPerMinute = 60,
    kMinutesPerHour = 60,
    kTenthsPerSecond = 10,
    kHoursLimit = 100
};

/** Adds lights from a base address while the light table has room. */
void dfs_addLights(uint32_t *lights, int32_t *count, uint32_t base, int number) {
    for (int i = 0; i < number && *count < kMaxLights; i++) {
        lights[i] = base + kLightBytes * (uint32_t)i;
        ++*count;
    }
}

/** Splits a tick count into the parts of the game clock. */
GameTime dfs_gameTime(int ticks, int rate) {
    int seconds = ticks / rate;
    int minutes = seconds / kSecondsPerMinute;
    int hours = minutes / kMinutesPerHour;
    return (GameTime){minutes, seconds % kSecondsPerMinute,
                      (ticks % rate) / (rate / kTenthsPerSecond),
                      hours >= kHoursLimit ? kHoursLimit - 1 : hours};
}
