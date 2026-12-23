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

/** The recent kill window of a streak in seconds, and the least match length in seconds. */
static const float kRecentSeconds = 3.0f;
static const float kMinMatchSeconds = 0.1f;

_Static_assert(offsetof(LifeStats, medals) == kLifeMedalsOffset, "Unexpected life stats layout");

/** Clears the life statistics and keeps the durations, as the guest does. */
void dfs_lifeReset(LifeStats *life) {
    // The guest retains all 34 floating point durations.
    bytes_zero(life, offsetof(LifeStats, duration));
    bytes_zero(&life->special, sizeof *life - offsetof(LifeStats, special));
}

/** Adds three signed words with the guest wraparound. */
static int32_t sum(int32_t a, int32_t b, int32_t c) {
    return (int32_t)((uint32_t)a + (uint32_t)b + (uint32_t)c);
}

/** Combines the life statistics of three lives into one. */
void dfs_lifeCombine(LifeStats *out, const LifeStats *a, const LifeStats *b, const LifeStats *c) {
    for (int i = 0; i < LifeCounts; ++i) {
        int32_t x = a->counts[i], y = b->counts[i], z = c->counts[i];
        if (i >= kCountBestFirst && i <= kCountBestLast) {
            int32_t best = x > y ? x : y;
            out->counts[i] = best > z ? best : z;
        } else {
            out->counts[i] = sum(x, y, z);
        }
    }
    for (int i = 0; i < LifeHits; ++i) {
        out->hits[i] = a->hits[i] + b->hits[i] + c->hits[i];
    }
    for (int i = 0; i < LifeScores; ++i) {
        out->scores[i] = sum(a->scores[i], b->scores[i], c->scores[i]);
    }
    for (int i = 0; i < LifeWeapons; ++i) {
        out->uses[i] = sum(a->uses[i], b->uses[i], c->uses[i]);
        out->duration[i] = a->duration[i] + b->duration[i] + c->duration[i];
    }
    out->distance = a->distance + b->distance + c->distance;
    out->special = out->reserved = -1;
    bytes_move(out->medals, b->medals, sizeof out->medals);
}

/** Gives the match time in seconds from a frame count. */
float dfs_matchTime(int32_t frames, float period) {
    return util_cvtSW(frames) * period;
}

/** Adds a float amount to a signed word the way the guest does. */
static void add(int32_t *x, float delta) {
    *x = util_cvtWS(util_cvtSW(*x) + delta);
}

/** Adds the statistics of a player row to the life statistics. */
void dfs_lifeAdd(LifeStats *life, const PlayerStats *row, int32_t frames, const int32_t *medals) {
    const float *v = row->values;
    life->counts[kCountFrames] = sum(life->counts[kCountFrames], frames, 0);
    add(&life->counts[kCountKills], v[StatKills]);
    add(&life->counts[kCountDeaths], v[StatDeaths]);
    for (int i = kCountBestFirst; i <= kCountBestLast; i++) {
        if (v[i + 1] > util_cvtSW(life->counts[i])) {
            life->counts[i] = util_cvtWS(v[i + 1]);
        }
    }
    add(&life->counts[kCountShots], v[StatShots]);
    add(&life->counts[kCountHits], v[StatHitsLanded]);
    life->hits[0] += v[StatHeadHits];
    for (int i = 1; i < LifeHits; i++) {
        life->hits[i] += v[StatHeadHits + 1 + i];
    }
    add(&life->scores[0], v[StatScoreFirst] - v[StatScoreSecond]);
    add(&life->scores[1], v[StatScoreSecond]);
    add(&life->scores[2], v[StatScoreThird]);
    for (int i = 0; i < StatGunSlots; i++) {
        add(&life->uses[i], row->guns[i][StatGunUses]);
        life->duration[i] += row->guns[i][StatGunTime];
    }
    add(&life->uses[StatGunSlots], v[StatLastSlotUses]);
    life->duration[StatGunSlots] += v[StatLastSlotTime];
    add(&life->special, v[StatSpecialKills]);
    life->distance += v[StatDistance];
    if (medals) {
        for (int j = 0; j < MedalSlots; j++) {
            if ((uint32_t)medals[j] < LifeMedals) {
                life->medals[medals[j]] = 1;
            }
        }
    }
}

/** Derives the ratios, the favorite gun and the rate of a player row. */
void dfs_calculateStats(PlayerStats *row, float seconds) {
    float *v = row->values;
    v[StatAccuracy] = v[StatShots] != 0.0f ? v[StatHitsLanded] / v[StatShots] : 0;
    v[StatMissRatio] = v[StatShots] != 0.0f ? (v[StatShots] - v[StatHitsLanded]) / v[StatShots] : 1;
    const int parts[] = {StatHeadHits, StatHitsLow, StatHitsMid, StatHitsHigh, StatHitsOther};
    for (size_t i = 0; i < sizeof parts / sizeof parts[0]; i++) {
        v[StatPartRatioFirst + i] = v[StatHitsLanded] != 0.0f ? v[parts[i]] / v[StatHitsLanded] : 0;
    }
    float best = 0, total = 0;
    int index = 0, value = 0;
    for (int i = 0; i < StatGunSlots; i++) {
        if (row->guns[i][StatGunTime] > best) {
            index = i;
            best = row->guns[i][StatGunTime];
            value = util_cvtWS(row->guns[i][StatGunUses]);
        }
        total += row->guns[i][StatGunTotal];
    }
    if (v[StatLastSlotTime] > best) {
        index = StatGunSlots;
        value = util_cvtWS(v[StatLastSlotUses]);
    }
    v[StatFavoriteGun] = (float)index;
    v[StatFavoriteGunUses] = util_cvtSW(value);
    v[StatFavoriteGunShare] = v[StatShots] > 0 ? v[StatFavoriteGunUses] / v[StatShots] : 0;
    v[StatRatePerSecond] = total / (seconds != 0.0f ? seconds : kMinMatchSeconds);
}

/** Extends the kill streak of a player and updates the best streak, burst and chain. */
static void streak(PlayerStats *p, float time) {
    if (p->streak) {
        p->cursor = (p->cursor + 1) % StatStreakTimes;
    }
    p->times[p->cursor] = time;
    p->streak = sum(p->streak, 1, 0);
    int recent = 0;
    for (int i = 0; i < StatStreakTimes && i < p->streak; i++) {
        recent +=
            p->times[(p->cursor + StatStreakTimes - i) % StatStreakTimes] > time - kRecentSeconds;
    }
    if (!p->chain) {
        p->chain = 1;
    }
    if (time < p->last + 2) {
        p->chain = sum(p->chain, 1, 0);
    }
    p->last = time;
    if (util_cvtSW(p->streak) > p->values[StatBestStreak]) {
        p->values[StatBestStreak] = util_cvtSW(p->streak);
    }
    if ((float)recent > p->values[StatBestRecent]) {
        p->values[StatBestRecent] = (float)recent;
    }
    if (util_cvtSW(p->chain) > p->values[StatBestChain]) {
        p->values[StatBestChain] = util_cvtSW(p->chain);
    }
}

/** Credits the killer with the kill, the pair tallies, the gun and the special kill. */
static void creditKiller(const KillEvent *kill) {
    if (!kill->from) {
        return;
    }
    kill->from->values[StatKills]++;
    if (kill->to) {
        (*kill->deaths)++;
        (*kill->kills)++;
    }
    if (kill->gun) {
        (*kill->gun)++;
    }
    if (kill->special) {
        kill->from->values[StatSpecialKills]++;
    }
}

/** Ends the streak of the victim and counts how it died. */
static void resetVictim(const KillEvent *kill) {
    if (!kill->to) {
        return;
    }
    kill->to->streak = kill->to->chain = kill->to->cursor = 0;
    kill->to->values[kill->suicide ? StatSuicides : StatKilledByOthers]++;
}

/** Records the length of the life the victim just ended as its smallest or largest. */
static void closeLife(PlayerStats *to) {
    if (!to) {
        return;
    }
    float *v = to->values;
    if (v[StatLifeNow] < v[StatLifeMin]) {
        v[StatLifeMin] = v[StatLifeNow];
    }
    if (v[StatLifeNow] > v[StatLifeMax]) {
        v[StatLifeMax] = v[StatLifeNow];
    }
    v[StatLifeNow] = 0;
}

/** Records one kill in the statistics of the killer and the victim. */
void dfs_kill(const KillEvent *kill) {
    if (kill->to) {
        kill->to->values[StatDeaths]++;
    }
    creditKiller(kill);
    resetVictim(kill);
    if (kill->from && !kill->suicide) {
        kill->from->values[StatEnemyKills]++;
        streak(kill->from, kill->time);
    }
    closeLife(kill->to);
}

/** Counts a hit on a body part for the shooter and, for the head, for the victim. */
void dfs_bodyHit(PlayerStats *from, PlayerStats *to, uint32_t part) {
    if (from && part < kBodyParts) {
        from->values[part < kBodyLowEnd   ? StatHitsLow
                     : part < kBodyMidEnd ? StatHitsMid
                     : part == kBodyHead  ? StatHeadHits
                                          : StatHitsHigh]++;
    }
    if (to && part == kBodyHead) {
        to->values[StatHeadTaken]++;
    }
}

/** Counts how many of the three award slots are filled. */
int dfs_awardCount(const int32_t *awards) {
    return (awards[0] != 0) + (awards[1] != 0) + (awards[2] != 0);
}
