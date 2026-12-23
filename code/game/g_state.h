// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/** The guest byte sizes of one player statistics row and of one bullet record. */
enum { StatsStride = 1368, BulletStride = 276 };

/** The sizes of the arrays of a statistics row and the number of players that have one. */
enum {
    StatValueCount = 69,
    StatGunSlots = 33,
    StatGunFields = 5,
    StatCharacters = 14,
    StatCharacterFields = 6,
    StatStreakTimes = 20,
    StatPlayers = 14
};

/** The positions in the values of a statistics row. */
enum {
    StatKills = 0,
    StatDeaths = 1,
    StatSuicides = 2,
    StatEnemyKills = 3,
    StatKilledByOthers = 4,
    StatBestStreak = 5,
    StatBestRecent = 6,
    StatBestChain = 7,
    StatShots = 8,
    StatHitsLanded = 9,
    StatAccuracy = 10,
    StatMissRatio = 11,
    StatHitsOther = 12,
    StatHeadHits = 13,
    StatHitsLow = 15,
    StatHitsMid = 16,
    StatHitsHigh = 17,
    StatPartRatioFirst = 18,
    StatScoreFirst = 23,
    StatScoreSecond = 24,
    StatHeadTaken = 27,
    StatScoreThird = 32,
    StatFavoriteGun = 43,
    StatFavoriteGunUses = 44,
    StatFavoriteGunShare = 45,
    StatDistance = 46,
    StatRatePerSecond = 59,
    StatLastSlotUses = 62,
    StatLastSlotTime = 63,
    StatSpecialKills = 64,
    StatLifeNow = 65,
    StatLifeMin = 66,
    StatLifeMax = 67
};

/** The positions in the fields of one gun of a statistics row. */
enum { StatGunUses = 0, StatGunTime = 3, StatGunTotal = 4 };

/** The statistics of one player, as the guest lays them out. */
typedef struct {
    float values[StatValueCount], guns[StatGunSlots][StatGunFields],
        characters[StatCharacters][StatCharacterFields];
    int32_t streak;
    float times[StatStreakTimes];
    int32_t cursor, chain;
    float last;
} PlayerStats;
void dfs_resetStatsRow(PlayerStats *row, float limit);
void dfs_resetStats(PlayerStats *rows, float limit);

/** The previous and next bullet of a linked list. */
typedef struct {
    int32_t next, prev;
} BulletLinks;

int32_t dfs_playerLimit(int32_t mode, uint32_t flags, int32_t players, int32_t active);

/** One column of the statistics rows, read from the first row down to a limit. */
typedef struct {
    const float *first;
    int32_t limit;
} StatColumn;
int dfs_statExtreme(StatColumn column, int count, float best, int maximum);
float dfs_statAverage(StatColumn column, int count);
void dfs_timePause(int32_t *paused, int pause);
int dfs_bulletGetGroupType(int32_t type);
int dfs_bulletTypeExplosive(int32_t type);
void dfs_insertBullet(BulletLinks *node, BulletLinks *neighbor, int32_t *end, int32_t index,
                      int head);

#ifdef __cplusplus
}
#endif
