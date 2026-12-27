// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_stats.h"
#include "g_bytes.h"
#include "g_util.h"
#include <stddef.h>
#include <string.h>

/** The guest offset of the medals in the life statistics. */
enum { kLifeMedalsOffset = 0x15c };

/** The positions in the counts of the life statistics, and the counts that keep a best value. */
enum {
    kCountFrames = 1,
    kCountKills = 2,
    kCountDeaths = 3,
    kCountBestFirst = 4,
    kCountBestLast = 6,
    kCountShots = 7,
    kCountHits = 8
};

/** The body part numbers: how many there are, where the low and middle groups end and the head. */
enum { kBodyParts = 18, kBodyLowEnd = 3, kBodyMidEnd = 11, kBodyHead = 11 };

_Static_assert(offsetof(LifeStats, medals) == kLifeMedalsOffset, "Unexpected life stats layout");

/** Clears the life statistics and keeps the durations, as the guest does. */
void dfs_lifeReset(LifeStats *life) {
    // The guest retains all 34 floating point durations.
    bytes_zero(life, offsetof(LifeStats, duration));
    bytes_zero(&life->special, sizeof *life - offsetof(LifeStats, special));
}

/** Gives the match time in seconds from a frame count. */
float dfs_matchTime(int32_t frames, float period) {
    return util_cvtSW(frames) * period;
}

/** Counts how many of the three award slots are filled. */
int dfs_awardCount(const int32_t *awards) {
    return (awards[0] != 0) + (awards[1] != 0) + (awards[2] != 0);
}
