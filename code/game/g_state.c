// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_state.h"
#include "g_bytes.h"
#include "g_util.h"
#include <string.h>

/** The game modes and flags that fix the player limit, and the limit they fix. */
enum { kFixedModeFirst = 6, kFixedModeSecond = 7, kFixedFlag = 0x20, kFixedPlayerLimit = 4 };

/** The bullet types of the group range and of the explosive range, each as first and end. */
enum { kGroupTypeFirst = 14, kGroupTypeEnd = 17, kExplosiveTypeFirst = 8, kExplosiveTypeEnd = 19 };

/** The time of the last kill that a reset row starts at, long before any real kill. */
static const float kIdleStart = -100.0f;

_Static_assert(sizeof(PlayerStats) == StatsStride, "Unexpected stats layout");

/** Clears the values, guns and characters of one row and sets its lowest life value. */
void dfs_resetStatsRow(PlayerStats *row, float limit) {
    bytes_zero(row->values, sizeof row->values);
    row->values[StatLifeMin] = limit;
    bytes_zero(row->guns, sizeof row->guns);
    bytes_zero(row->characters, sizeof row->characters);
}

/** Resets the statistics row of every player. */
void dfs_resetStats(PlayerStats *rows, float limit) {
    for (int i = 0; i < StatPlayers; ++i) {
        dfs_resetStatsRow(&rows[i], limit);
        rows[i].streak = rows[i].cursor = rows[i].chain = 0;
        rows[i].last = kIdleStart;
    }
}

/** Gives how many players the match counts for a mode. */
int32_t dfs_playerLimit(int32_t mode, uint32_t flags, int32_t players, int32_t active) {
    if (mode == kFixedModeFirst || mode == kFixedModeSecond || (flags & kFixedFlag)) {
        return kFixedPlayerLimit;
    }
    int32_t count = (int32_t)((uint32_t)players + (uint32_t)active);
    return count < StatPlayers ? count : StatPlayers;
}

/** Moves the pause state to paused or to resumed when the request differs. */
void dfs_timePause(int32_t *paused, int pause) {
    if (!*paused && pause) {
        *paused = 1;
    } else if (*paused && !pause) {
        *paused = -1;
    }
}

/** Tells whether a bullet type belongs to the group range. */
int dfs_bulletGetGroupType(int32_t type) {
    return type >= kGroupTypeFirst && type < kGroupTypeEnd;
}
/** Tells whether a bullet type belongs to the explosive range. */
int dfs_bulletTypeExplosive(int32_t type) {
    return type >= kExplosiveTypeFirst && type < kExplosiveTypeEnd;
}

/** Links a bullet to the head or the tail of its list and makes it the new end. */
void dfs_insertBullet(BulletLinks *node, BulletLinks *neighbor, int32_t *end, int32_t index,
                      int head) {
    if (head) {
        neighbor->prev = index;
        node->next = *end;
        node->prev = -1;
    } else {
        neighbor->next = index;
        node->next = -1;
        node->prev = *end;
    }
    *end = index;
}
