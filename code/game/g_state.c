// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_state.h"
#include "g_util.h"
#include <string.h>

_Static_assert(sizeof(PlayerStats) == StatsStride, "Unexpected stats layout");

void dfs_resetStatsRow(PlayerStats *row, float limit) {
    memset(row->values, 0, sizeof row->values);
    row->values[66] = limit;
    memset(row->guns, 0, sizeof row->guns);
    memset(row->characters, 0, sizeof row->characters);
}

void dfs_resetStats(PlayerStats *rows, float limit) {
    for (int i = 0; i < 14; ++i) {
        dfs_resetStatsRow(&rows[i], limit);
        rows[i].streak = rows[i].cursor = rows[i].chain = 0;
        rows[i].last = -100.0f;
    }
}

static float statValue(StatColumn column, int i) {
    return i < column.limit ? column.first[i * (StatsStride / sizeof(float))] : 0.0f;
}

int dfs_statExtreme(StatColumn column, int count, float best, int maximum) {
    int index = -1;
    for (int i = 0; i < count; ++i) {
        float value = statValue(column, i);
        if (maximum ? value > best : value < best) {
            best = value;
            index = i;
        }
    }
    return index;
}

float dfs_statAverage(StatColumn column, int count) {
    float sum = 0;
    for (int i = 0; i < count; ++i)
        sum += statValue(column, i);
    return util_ratio(sum, (float)count);
}

int32_t dfs_playerLimit(int32_t mode, uint32_t flags, int32_t players, int32_t active) {
    if (mode == 6 || mode == 7 || (flags & 0x20))
        return 4;
    int32_t count = (int32_t)((uint32_t)players + active);
    return count < 14 ? count : 14;
}

void dfs_timePause(int32_t *paused, int pause) {
    if (!*paused && pause)
        *paused = 1;
    else if (*paused && !pause)
        *paused = -1;
}

int dfs_bulletGetGroupType(int32_t type) {
    return type >= 14 && type < 17;
}
int dfs_bulletTypeExplosive(int32_t type) {
    return type >= 8 && type < 19;
}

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
