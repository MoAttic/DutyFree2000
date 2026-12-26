// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
// Portable scoring and draw order from matched game/stats.c.
#include "g_stats.h"
#include "g_util.h"
#include <stddef.h>

/** Sizes of the medal tables: medals per player, player rows, guns and award slots. */
enum { kMedalCount = 48, kMedalRows = 14, kGunCount = 33, kMedalSlots = 3 };

/** Which rows a rule looks at: every participant or only the human players. */
enum { kAllParticipants, kPlayersOnly };

/** Columns of the per player stat values that the medal rules read. The number is the column. */
enum {
    kStat8 = 8,
    kStat42 = 42,
    kStat46 = 46,
    kStat47 = 47,
    kStat48 = 48,
    kStat49 = 49,
    kStat50 = 50,
    kStat51 = 51,
    kStat52 = 52,
    kStat53 = 53,
    kStat54 = 54,
    kStat55 = 55,
    kStat56 = 56,
    kStat57 = 57,
    kStat58 = 58,
    kStat59 = 59,
    kStat66 = 66,
    kStat67 = 67,
    kStat68 = 68
};

/** Columns read by the average and streak rules. */
enum { kStat25 = 25, kStat32 = 32, kStat38 = 38, kStat39 = 39, kStat40 = 40 };

/** Medal numbers that the rules award directly. The number is the medal. */
enum {
    kMedal14 = 14,
    kMedal15 = 15,
    kMedal20 = 20,
    kMedal21 = 21,
    kMedal22 = 22,
    kMedal23 = 23,
    kMedal24 = 24,
    kMedal26 = 26,
    kMedal27 = 27,
    kMedal28 = 28,
    kMedal29 = 29,
    kMedal30 = 30,
    kMedal31 = 31,
    kMedal33 = 33,
    kMedal34 = 34,
    kMedal35 = 35,
    kMedal37 = 37,
    kMedal38 = 38,
    kMedal39 = 39,
    kMedal40 = 40,
    kMedal41 = 41,
    kMedal42 = 42,
    kMedal44 = 44,
    kMedal45 = 45,
    kMedal46 = 46,
    kMedal47 = 47,
    kSoloMedal = 43
};

/** Match modes that unlock extra medals, and the medal flag bit that turns the rank medal off. */
enum { kModeLastStand = 2, kModeSpecial = 5, kFlagNoRank = 1 };

/** Columns of the character and gun rows that the rates read. */
enum { kCharacterKills = 4, kCharacterRate = 5, kGunShots = 3, kCharacterPairs = 0 };

/** Draw limits: the tries per slot, the most players that qualify for each medal check. */
enum { kDrawTries = 24, kSoloOdds = 10, kMinPlayersForSpread = 3, kMinPlayersForTimes = 4 };

/** Least elapsed seconds that a rate may divide by when the match has none. */
static const float kMinSeconds = 0.1f;

/** The percent scale of the gun weights. */
static const float kPercentScale = 100.0f;

/** Elapsed seconds after which the medals are drawn, and after which a laggard counts. */
static const float kDrawAfterSeconds = 60.0f;
static const float kLaggardAfterSeconds = 120.0f;

/** Factors that turn rates into medal scores. */
static const float kKillRateScale = 2.7f;
static const float kHitRateScale = 1.2f;
static const float kStreakScale = 15.0f;
static const float kPaceScale = 65.0f;
static const float kShareScale = 0.8f;
static const float kShareOffset = 0.7f;

/** Thresholds of the explicit rules. */
static const float kAverageGateMin = 20.0f;
static const float kFightRatioMin = 0.04f;
static const float kSpreadKillsMin = 20.0f;
static const float kSpreadRatioMin = 3.0f;
static const float kSpreadVictimMin = 20.0f;
static const float kTimeLeaderMin = 25.0f;
static const float kHeadshotRatioMin = 0.3f;
static const float kHeadshotMin = 4.0f;
static const float kModeLeaderMin = 4.0f;
static const int kModeWinMin = 4;
static const int kLowSentinel = 999999;

/** One medal won by the leader of a stat when its value passes a threshold. */
typedef struct {
    int pick, scope, check;
    float min;
    int inclusive, medal;
} LeaderRule;

/** One medal won by the leader of a stat when a gate stat and its value both pass. */
typedef struct {
    int pick, check;
    float gateMin, min;
    int medal;
} GatedLeaderRule;

/** One medal that every row passing a threshold wins. */
typedef struct {
    int stat;
    float min;
    int inclusive, scope, medal;
} ThresholdRule;

/** One streak medal for the leader of a stat and the laggard medal for the others. */
typedef struct {
    int stat;
    float min;
    int leader, laggard;
} StreakRule;

/** The scores of one player for every medal. */
typedef float MedalScores[kMedalCount];

static const LeaderRule kLeaderRules[] = {
    {0, kAllParticipants, 0, 15.0f, 0, 0},   {1, kAllParticipants, 1, 10.0f, 0, 1},
    {2, kPlayersOnly, 2, 4.0f, 0, 2},        {14, kAllParticipants, 14, 6.0f, 0, 10},
    {28, kAllParticipants, 28, 6.0f, 0, 11}, {23, kAllParticipants, 23, 5.0f, 0, 12},
    {24, kAllParticipants, 24, 3.0f, 0, 13}, {60, kPlayersOnly, 60, 15.0f, 1, 32},
};

static const GatedLeaderRule kGatedLeaderRules[] = {
    {10, 10, 20.0f, 0.7f, 6},
    {11, 11, 20.0f, 0.7f, 7},
    {22, 22, 30.0f, 0.1f, 8},
    {13, 18, 15.0f, 0.1f, 9},
};

static const ThresholdRule kThresholdRules[] = {
    {5, 7.0f, 1, kAllParticipants, 3},  {6, 4.0f, 1, kAllParticipants, 4},
    {7, 10.0f, 0, kAllParticipants, 5}, {61, 5.0f, 1, kAllParticipants, 36},
    {53, 0.1f, 0, kPlayersOnly, 25},
};

static const StreakRule kStreakRules[] = {
    {33, 3.0f, 16, 18},
    {34, 2.0f, 17, 19},
};

/** Wraps one stat of every row as a column. */
static StatColumn column(PlayerStats *rows, int stat, int n) {
    return (StatColumn){&rows[0].values[stat], n};
}

/** Finds the row with the highest value of a stat among the first rows. */
static int maximum(PlayerStats *rows, int stat, int n) {
    return dfs_statExtreme(column(rows, stat, n), n, -1, 1);
}

/** Averages one stat over the first rows. */
static float mean(PlayerStats *rows, int stat, int n) {
    return dfs_statAverage(column(rows, stat, n), n);
}

/** Gives the number of rows a rule scope covers. */
static int scopeRows(const MedalMatch *m, int scope) {
    return scope == kPlayersOnly ? m->players : m->participants;
}

/** Tells whether a value passes a threshold that may include its edge. */
static int passes(float value, float min, int inclusive) {
    return inclusive ? value >= min : value > min;
}

/** Fills the per second rates of one row. */
static void rateRow(PlayerStats *row, int n, float seconds) {
    for (int j = 0; j < n; j++) {
        row->characters[j][kCharacterRate] = row->characters[j][kCharacterKills] / seconds;
    }
    if (row->values[kStat47] != 0.0f) {
        row->values[kStat49] = row->values[kStat48] / row->values[kStat47];
        row->values[kStat51] = row->values[kStat50] / row->values[kStat47];
    } else {
        row->values[kStat49] = 0.0f;
        row->values[kStat51] = 0.0f;
    }
    row->values[kStat53] = row->values[kStat52] / seconds;
    row->values[kStat55] = row->values[kStat54] / seconds;
    row->values[kStat57] = row->values[kStat56] / seconds;
}

/** Sums the weighted gun rates of every row and keeps each row's share. */
static float gunTotals(const MedalMatch *m, float seconds, float *weighted) {
    PlayerStats *rows = m->rows;
    float total = 0;
    for (int j = 0; j < m->participants; j++) {
        weighted[j] = 0.0f;
        for (int g = 0; g < kGunCount; g++) {
            weighted[j] += (rows[j].guns[g][kGunShots] / seconds) *
                           (1.0f - util_cvtSW(m->weight(m->guest, g)) / kPercentScale);
        }
        total += weighted[j];
    }
    return total;
}

/** Fills the rate stats of every row before the medals are scored. */
static void rates(const MedalMatch *m) {
    PlayerStats *rows = m->rows;
    int n = m->participants, players = m->players;
    float seconds = m->elapsed, weighted[kMedalRows];
    if (seconds == 0.0f) {
        seconds = kMinSeconds;
    }

    for (int i = 0; i < n; i++) {
        rateRow(&rows[i], n, seconds);
    }
    float total = gunTotals(m, seconds, weighted);
    for (int j = 0; j < n; j++) {
        float value = 0.0f;
        if (total != 0.0f) {
            value = weighted[j] / (total / (float)n);
        }
        rows[j].values[kStat42] = value;
    }
    for (int i = 0; i < n; i++) {
        rows[i].values[kStat58] = 0.0f;
    }
    for (int i = 0; i < players; i++) {
        for (int j = 0; j < players; j++) {
            rows[i].values[kStat58] += rows[j].characters[i][kCharacterRate];
        }
    }
}

/** Awards the medals that go to the leader of a stat, with and without a gate. */
static void scoreLeaders(const MedalMatch *m, MedalScores *scores) {
    PlayerStats *rows = m->rows;
    for (size_t k = 0; k < sizeof kLeaderRules / sizeof kLeaderRules[0]; k++) {
        const LeaderRule *r = &kLeaderRules[k];
        int i = maximum(rows, r->pick, scopeRows(m, r->scope));
        if (i >= 0 && passes(rows[i].values[r->check], r->min, r->inclusive)) {
            scores[i][r->medal] = 1.0f;
        }
    }
    for (size_t k = 0; k < sizeof kGatedLeaderRules / sizeof kGatedLeaderRules[0]; k++) {
        const GatedLeaderRule *r = &kGatedLeaderRules[k];
        int i = maximum(rows, r->pick, m->players);
        if (i >= 0 && rows[i].values[kStat8] > r->gateMin && rows[i].values[r->check] > r->min) {
            scores[i][r->medal] = 1.0f;
        }
    }
}

/** Awards the medals that every row passing a stat threshold wins. */
static void scoreThresholds(const MedalMatch *m, MedalScores *scores) {
    PlayerStats *rows = m->rows;
    for (size_t k = 0; k < sizeof kThresholdRules / sizeof kThresholdRules[0]; k++) {
        const ThresholdRule *r = &kThresholdRules[k];
        for (int i = 0; i < scopeRows(m, r->scope); i++) {
            if (passes(rows[i].values[r->stat], r->min, r->inclusive)) {
                scores[i][r->medal] = 1.0f;
            }
        }
    }
    for (int i = 0; i < m->participants; i++) {
        if (rows[i].values[0] == 0.0f) {
            scores[i][kMedal40] = 1.0f;
        }
    }
}

/** Awards the medals that need the field average of a stat to be positive. */
static void scoreAverages(const MedalMatch *m, MedalScores *scores) {
    PlayerStats *rows = m->rows;
    int n = m->participants;
    float avg25 = mean(rows, kStat25, n);
    for (int i = 0; i < n; i++) {
        if (avg25 > 0.0f && rows[i].values[kStat25] >= kAverageGateMin) {
            scores[i][kMedal14] = 1.0f;
        }
    }
    float avg32 = mean(rows, kStat32, n);
    for (int i = 0; i < n; i++) {
        if (avg32 > 0.0f && rows[i].values[kStat32] >= kAverageGateMin &&
            util_ratio(rows[i].values[kStat32], rows[i].values[kStat8]) >= kFightRatioMin) {
            scores[i][kMedal15] = 1.0f;
        }
    }
}

/** Awards the streak medals to the leader and the laggard medals to quiet players. */
static void scoreStreaks(const MedalMatch *m, MedalScores *scores) {
    PlayerStats *rows = m->rows;
    for (size_t k = 0; k < sizeof kStreakRules / sizeof kStreakRules[0]; k++) {
        const StreakRule *r = &kStreakRules[k];
        int i = maximum(rows, r->stat, m->participants);
        if (i < 0 || !(rows[i].values[r->stat] > r->min)) {
            continue;
        }
        scores[i][r->leader] = 1.0f;
        for (i = 0; i < m->players; i++) {
            if (m->elapsed > kLaggardAfterSeconds && rows[i].values[r->stat] < 1.0f) {
                scores[i][r->laggard] = 1.0f;
            }
        }
    }
}

/** Awards the medals that compare each row with the field average of the pace stat. */
static void scorePace(const MedalMatch *m, MedalScores *scores) {
    PlayerStats *rows = m->rows;
    int n = m->participants, players = m->players;
    float avg46 = mean(rows, kStat46, n);
    for (int i = 0; i < n; i++) {
        float value = rows[i].values[kStat46];
        float ratio = 0.0f;
        if (avg46 > 0.0f) {
            ratio = value / avg46;
        }
        if (ratio > 0.0f) {
            scores[i][kMedal21] = (1.0f / ratio) * 0.5f;
            if (i < players) {
                scores[i][kMedal20] = (1.0f / ratio) * kPaceScale * rows[i].values[kStat59];
            }
        }
    }
    // The guest starts the second sum with the first average.
    float avgAll = avg46;
    for (int i = 0; i < n; i++) {
        avgAll += rows[i].values[kStat46];
    }
    avgAll /= (float)n;
    for (int i = 0; i < n; i++) {
        float value = rows[i].values[kStat46];
        float score = 0.0f;
        if (avgAll > 0.0f) {
            score = value / avgAll;
        }
        scores[i][kMedal42] = scores[i][kMedal22] = score * kShareScale;
    }
}

/** Awards the medals that scale a rate stat of each row. */
static void scoreRates(const MedalMatch *m, MedalScores *scores) {
    PlayerStats *rows = m->rows;
    int n = m->participants, players = m->players;
    float avgKills = mean(rows, 0, n);
    for (int i = 0; i < n; i++) {
        scores[i][kMedal23] = rows[i].values[kStat49] * kKillRateScale;
    }
    for (int i = 0; i < players; i++) {
        scores[i][kMedal24] = rows[i].values[kStat51] * kHitRateScale;
    }
    if (players >= 2) {
        for (int i = 0; i < players; i++) {
            scores[i][kMedal27] = (1.0f - rows[i].values[kStat58]) * kHitRateScale;
        }
    }
    for (int i = 0; i < players; i++) {
        if (scores[i][kMedal27] >= 1.0f && rows[i].values[0] > avgKills) {
            scores[i][kMedal41] = scores[i][kMedal26] = 1.0f;
        }
    }
    for (int i = 0; i < players; i++) {
        scores[i][kMedal28] = rows[i].values[kStat55] * kStreakScale;
    }
    for (int i = 0; i < n; i++) {
        scores[i][kMedal37] = scores[i][kMedal29] =
            util_ratio(1.0f, rows[i].values[kStat42]) - 1.0f + kShareOffset;
    }
    for (int i = 0; i < n; i++) {
        scores[i][kMedal30] = (rows[i].values[kStat42] - 1.0f) * 0.5f + kShareOffset;
    }
}

/** Awards the rank medal to the row with the highest rank stat when the flags allow it. */
static void scoreRank(const MedalMatch *m, MedalScores *scores) {
    PlayerStats *rows = m->rows;
    if (m->flags & kFlagNoRank) {
        return;
    }
    float high = 0.0f;
    int j = -1;
    for (int i = 0; i < m->participants; i++) {
        if (rows[i].values[kStat40] > high) {
            high = rows[i].values[kStat40];
            j = i;
        }
    }
    if (j >= 0 && m->rank(m->guest, j)) {
        scores[j][kMedal31] = 1.0f;
    }
}

/** Awards the medals that only two match modes unlock. */
static void scoreModes(const MedalMatch *m, MedalScores *scores) {
    PlayerStats *rows = m->rows;
    int n = m->participants;
    if (m->mode == kModeLastStand) {
        int i = maximum(rows, kStat38, n);
        if (i >= 0 && rows[i].values[kStat38] >= kModeLeaderMin) {
            scores[i][kMedal33] = 1.0f;
        }
    }
    if (m->mode != kModeSpecial && m->mode != kModeLastStand) {
        return;
    }
    int bestScore = -1, winner = -1;
    for (int i = 0; i < n; i++) {
        if (rows[i].values[kStat39] >= (float)bestScore) {
            bestScore = (int)rows[i].values[kStat39];
            winner = i;
        }
    }
    if (bestScore >= kModeWinMin) {
        scores[winner][kMedal34] = 1.0f;
    }
    int low = kLowSentinel, j = -1;
    for (int i = 0; i < n; i++) {
        if (rows[i].values[kStat39] <= (float)low) {
            low = (int)rows[i].values[kStat39];
            j = i;
        }
    }
    if (j >= 0 && rows[j].values[0] < mean(rows, 0, n)) {
        scores[j][kMedal35] = 1.0f;
    }
}

/** Awards the spread medal to a row whose kills fall on one victim and the victim medal. */
static void scoreSpread(const MedalMatch *m, MedalScores *scores, int i) {
    PlayerStats *rows = m->rows;
    int n = m->participants;
    int count = 0;
    for (int j = 0; j < n; j++) {
        count = (int)((float)count + rows[i].characters[j][kCharacterPairs]);
    }
    const int perPlayer = count / n;
    float average = (float)perPlayer;
    if (!(average > 0.0f)) {
        return;
    }
    for (int j = 0; j < n; j++) {
        if (rows[i].characters[j][kCharacterPairs] / average > kSpreadRatioMin) {
            scores[i][kMedal39] = 1.0f;
            if (rows[j].values[1] > kSpreadVictimMin && i < m->players) {
                scores[j][kMedal38] = 1.0f;
            }
        }
    }
}

/** Awards the medals that depend on how the kills of a row spread over the others. */
static void scoreRivals(const MedalMatch *m, MedalScores *scores) {
    PlayerStats *rows = m->rows;
    int n = m->participants;
    for (int i = 0; i < n; i++) {
        if (rows[i].values[0] >= kSpreadKillsMin && n >= kMinPlayersForSpread) {
            scoreSpread(m, scores, i);
        }
    }
    for (int i = 0; i < n; i++) {
        if (scores[i][kMedal39] != 0.0f) {
            scores[i][kMedal38] = 0.0f;
        }
    }
}

/** Awards the medals for the fastest times and the headshot leader. */
static void scoreTimed(const MedalMatch *m, MedalScores *scores) {
    PlayerStats *rows = m->rows;
    int n = m->participants, players = m->players;
    int fastest = dfs_statExtreme(column(rows, kStat66, n), n, m->limit, 0);
    if (fastest >= 0 && n >= kMinPlayersForTimes) {
        scores[fastest][kMedal44] = 1.0f;
    }
    int i = maximum(rows, kStat67, n);
    if (i >= 0 && n >= kMinPlayersForTimes && rows[i].values[kStat67] > kTimeLeaderMin) {
        scores[i][kMedal46] = scores[i][kMedal45] = 1.0f;
    }
    i = maximum(rows, kStat68, players);
    if (i >= 0 && rows[i].values[kStat68] > kHeadshotMin &&
        util_ratio(rows[i].values[kStat68], rows[i].values[0]) > kHeadshotRatioMin) {
        scores[i][kMedal47] = 1.0f;
    }
}

/** Scores every medal for every row of the match. */
static void score(const MedalMatch *m, MedalScores *scores) {
    scoreLeaders(m, scores);
    scoreThresholds(m, scores);
    scoreAverages(m, scores);
    scoreStreaks(m, scores);
    scorePace(m, scores);
    scoreRates(m, scores);
    scoreRank(m, scores);
    scoreModes(m, scores);
    scoreRivals(m, scores);
    scoreTimed(m, scores);
}

/** Tells whether an earlier slot or player already holds a medal. */
static int used(const MedalMatch *m, int slot, int player, int candidate) {
    for (int k = 0; k <= slot; k++) {
        int end = k == slot ? player : m->players;
        for (int i = 0; i < end; i++) {
            if (m->medals[i][k] == candidate) {
                return 1;
            }
        }
    }
    return 0;
}

/** Draws the medal of one slot for one player and stores its award name. */
static void drawMedal(const MedalMatch *m, MedalScores *scores, int slot, int i) {
    int *row = m->medals[i];
    row[slot] = -1;
    if (m->elapsed > kDrawAfterSeconds) {
        for (int tries = 0; row[slot] == -1 && tries < kDrawTries; tries++) {
            int candidate = (int)(util_newrnd(m->seed, m->count) % kMedalCount);
            const int follows = !slot || row[slot - 1] != -1;
            if (follows && scores[i][candidate] >= 1 && !used(m, slot, i, candidate)) {
                row[slot] = candidate;
            }
        }
    }
    if (m->participants == 1) {
        row[slot] = util_newrnd(m->seed, m->count) % kSoloOdds == 0 && !slot ? kSoloMedal : -1;
    }
    m->awards[i][slot] = row[slot] < 0 && slot ? 0 : m->name(m->guest, row[slot]);
}

/** Clears an award that repeats an earlier slot of the same player. */
static void dedupeAwards(const MedalMatch *m) {
    for (int i = 0; i < m->players; i++) {
        uint32_t *a = m->awards[i];
        if (a[0] == a[1]) {
            a[1] = 0;
        }
        if (a[1] == a[2] || a[0] == a[2]) {
            a[2] = 0;
        }
    }
}

/** Scores the medals of a match and draws up to three of them for every player. */
void dfs_calcMedals(const MedalMatch *m) {
    if (m->participants <= 0) {
        return;
    }
    rates(m);
    MedalScores scores[kMedalRows] = {0};
    score(m, scores);
    // Draw slot by slot. Failed later slots still advance the guest RNG.
    for (int slot = 0; slot < kMedalSlots; slot++) {
        for (int i = 0; i < m->players; i++) {
            drawMedal(m, scores, slot, i);
        }
    }
    dedupeAwards(m);
}
