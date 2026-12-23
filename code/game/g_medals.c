// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
// Portable scoring and draw order from matched game/stats.c.
#include "g_stats.h"
#include "g_util.h"

typedef float MedalScores[48];

static StatColumn column(PlayerStats *rows, int stat, int n) {
    return (StatColumn){&rows[0].values[stat], n};
}
static int maximum(PlayerStats *rows, int stat, int n) {
    return dfs_statExtreme(column(rows, stat, n), n, -1, 1);
}
static float mean(PlayerStats *rows, int stat, int n) {
    return dfs_statAverage(column(rows, stat, n), n);
}

static void rates(const MedalMatch *m) {
    PlayerStats *rows = m->rows;
    int n = m->participants, players = m->players;
    float seconds = m->elapsed, total = 0, weighted[14];
    int i, j, g;
    if (!seconds)
        seconds = 0.1f;

    for (i = 0; i < n; i++) {
        for (j = 0; j < n; j++) {
            rows[i].characters[j][5] = rows[i].characters[j][4] / seconds;
        }
        if (rows[i].values[47]) {
            rows[i].values[49] = rows[i].values[48] / rows[i].values[47];
            rows[i].values[51] = rows[i].values[50] / rows[i].values[47];
        } else {
            rows[i].values[49] = 0.0f;
            rows[i].values[51] = 0.0f;
        }
        rows[i].values[53] = rows[i].values[52] / seconds;
        rows[i].values[55] = rows[i].values[54] / seconds;
        rows[i].values[57] = rows[i].values[56] / seconds;
    }
    for (j = 0; j < n; j++) {
        weighted[j] = 0.0f;
        for (g = 0; g < 33; g++) {
            weighted[j] += (rows[j].guns[g][3] / seconds) *
                           (1.0f - util_cvtSW(m->weight(m->guest, g)) / 100.0f);
        }
        total += weighted[j];
    }
    for (j = 0; j < n; j++) {
        float value = 0.0f;
        if (total != 0.0f)
            value = weighted[j] / (total / n);
        rows[j].values[42] = value;
    }
    for (i = 0; i < n; i++)
        rows[i].values[58] = 0.0f;
    for (i = 0; i < players; i++) {
        for (j = 0; j < players; j++) {
            rows[i].values[58] += rows[j].characters[i][5];
        }
    }
}
static void score(const MedalMatch *m, MedalScores *scores) {
    PlayerStats *rows = m->rows;
    int n = m->participants, players = m->players;
    int i, j, bestScore, winner, fastest;
    float average, avg25, avg32, avg46, avgAll;
    float avgKills = mean(rows, 0, n);
    i = maximum(rows, 0, n);
    if (i >= 0 && rows[i].values[0] > 15.0f)
        scores[i][0] = 1.0f;
    i = maximum(rows, 1, n);
    if (i >= 0 && rows[i].values[1] > 10.0f)
        scores[i][1] = 1.0f;
    for (i = 0; i < n; i++)
        if (!rows[i].values[0])
            scores[i][40] = 1.0f;
    i = maximum(rows, 2, players);
    if (i >= 0 && rows[i].values[2] > 4.0f)
        scores[i][2] = 1.0f;
    for (i = 0; i < n; i++)
        if (rows[i].values[5] >= 7.0f)
            scores[i][3] = 1.0f;
    for (i = 0; i < n; i++)
        if (rows[i].values[6] >= 4.0f)
            scores[i][4] = 1.0f;
    for (i = 0; i < n; i++)
        if (rows[i].values[7] > 10.0f)
            scores[i][5] = 1.0f;
    i = maximum(rows, 10, players);
    if (i >= 0 && rows[i].values[8] > 20.0f && rows[i].values[10] > 0.7f)
        scores[i][6] = 1.0f;
    i = maximum(rows, 11, players);
    if (i >= 0 && rows[i].values[8] > 20.0f && rows[i].values[11] > 0.7f)
        scores[i][7] = 1.0f;
    i = maximum(rows, 22, players);
    if (i >= 0 && rows[i].values[8] > 30.0f && rows[i].values[22] > 0.1f)
        scores[i][8] = 1.0f;
    i = maximum(rows, 13, players);
    if (i >= 0 && rows[i].values[8] > 15.0f && rows[i].values[18] > 0.1f)
        scores[i][9] = 1.0f;
    i = maximum(rows, 14, n);
    if (i >= 0 && rows[i].values[14] > 6.0f)
        scores[i][10] = 1.0f;
    i = maximum(rows, 28, n);
    if (i >= 0 && rows[i].values[28] > 6.0f)
        scores[i][11] = 1.0f;
    i = maximum(rows, 23, n);
    if (i >= 0 && rows[i].values[23] > 5.0f)
        scores[i][12] = 1.0f;
    i = maximum(rows, 24, n);
    if (i >= 0 && rows[i].values[24] > 3.0f)
        scores[i][13] = 1.0f;
    avg25 = mean(rows, 25, n);
    for (i = 0; i < n; i++) {
        if (avg25 > 0.0f && rows[i].values[25] >= 20.0f)
            scores[i][14] = 1.0f;
    }
    avg32 = mean(rows, 32, n);
    for (i = 0; i < n; i++) {
        if (avg32 > 0.0f && rows[i].values[32] >= 20.0f &&
            util_ratio(rows[i].values[32], rows[i].values[8]) >= 0.04f)
            scores[i][15] = 1.0f;
    }
    i = maximum(rows, 33, n);
    if (i >= 0 && rows[i].values[33] > 3.0f) {
        scores[i][16] = 1.0f;
        for (i = 0; i < players; i++) {
            if (m->elapsed > 120.0f && rows[i].values[33] < 1.0f)
                scores[i][18] = 1.0f;
        }
    }
    i = maximum(rows, 34, n);
    if (i >= 0 && rows[i].values[34] > 2.0f) {
        scores[i][17] = 1.0f;
        for (i = 0; i < players; i++) {
            if (m->elapsed > 120.0f && rows[i].values[34] < 1.0f)
                scores[i][19] = 1.0f;
        }
    }
    avg46 = mean(rows, 46, n);
    for (i = 0; i < n; i++) {
        float value = rows[i].values[46];
        float ratio = 0.0f;
        if (avg46 > 0.0f)
            ratio = value / avg46;
        if (ratio > 0.0f) {
            scores[i][21] = (1.0f / ratio) * 0.5f;
            if (i < players)
                scores[i][20] = (1.0f / ratio) * 65.0f * rows[i].values[59];
        }
    }
    // The guest starts the second sum with the first average.
    avgAll = avg46;
    for (i = 0; i < n; i++)
        avgAll += rows[i].values[46];
    avgAll /= n;
    for (i = 0; i < n; i++) {
        float value = rows[i].values[46];
        float score = 0.0f;
        if (avgAll > 0.0f)
            score = value / avgAll;
        scores[i][42] = scores[i][22] = score * 0.8f;
    }
    for (i = 0; i < n; i++)
        scores[i][23] = rows[i].values[49] * 2.7f;
    for (i = 0; i < players; i++)
        scores[i][24] = rows[i].values[51] * 1.2f;
    for (i = 0; i < players; i++) {
        if (rows[i].values[53] > 0.1f)
            scores[i][25] = 1.0f;
    }
    if (players >= 2) {
        for (i = 0; i < players; i++)
            scores[i][27] = (1.0f - rows[i].values[58]) * 1.2f;
    }
    for (i = 0; i < players; i++) {
        if (scores[i][27] >= 1.0f && rows[i].values[0] > avgKills) {
            scores[i][41] = scores[i][26] = 1.0f;
        }
    }
    for (i = 0; i < players; i++)
        scores[i][28] = rows[i].values[55] * 15.0f;
    for (i = 0; i < n; i++)
        scores[i][37] = scores[i][29] = util_ratio(1.0f, rows[i].values[42]) - 1.0f + 0.7f;
    for (i = 0; i < n; i++)
        scores[i][30] = (rows[i].values[42] - 1.0f) * 0.5f + 0.7f;
    if (!(m->flags & 1)) {
        float high = 0.0f;
        j = -1;
        for (i = 0; i < n; i++) {
            if (rows[i].values[40] > high) {
                high = rows[i].values[40];
                j = i;
            }
        }
        if (j >= 0 && m->rank(m->guest, j))
            scores[j][31] = 1.0f;
    }
    i = maximum(rows, 60, players);
    if (i >= 0 && rows[i].values[60] >= 15.0f)
        scores[i][32] = 1.0f;
    if (m->mode == 2) {
        i = maximum(rows, 38, n);
        if (i >= 0 && rows[i].values[38] >= 4.0f)
            scores[i][33] = 1.0f;
    }
    if (m->mode == 5 || m->mode == 2) {
        int low;
        bestScore = -1;
        winner = -1;
        for (i = 0; i < n; i++) {
            if (rows[i].values[39] >= bestScore) {
                bestScore = rows[i].values[39];
                winner = i;
            }
        }
        if (bestScore >= 4)
            scores[winner][34] = 1.0f;
        low = 999999;
        j = -1;
        for (i = 0; i < n; i++) {
            if (rows[i].values[39] <= low) {
                low = rows[i].values[39];
                j = i;
            }
        }
        if (j >= 0 && rows[j].values[0] < avgKills)
            scores[j][35] = 1.0f;
    }
    for (i = 0; i < n; i++)
        if (rows[i].values[61] >= 5.0f)
            scores[i][36] = 1.0f;
    for (i = 0; i < n; i++) {
        if (rows[i].values[0] >= 20.0f && n >= 3) {
            int count = 0;
            for (j = 0; j < n; j++)
                count += rows[i].characters[j][0];
            average = count / n;
            if (average > 0.0f) {
                for (j = 0; j < n; j++) {
                    if (rows[i].characters[j][0] / average > 3.0f) {
                        scores[i][39] = 1.0f;
                        if (rows[j].values[1] > 20.0f && i < players)
                            scores[j][38] = 1.0f;
                    }
                }
            }
        }
    }
    for (i = 0; i < n; i++)
        if (scores[i][39])
            scores[i][38] = 0.0f;
    fastest = dfs_statExtreme(column(rows, 66, n), n, m->limit, 0);
    if (fastest >= 0 && n >= 4)
        scores[fastest][44] = 1.0f;
    i = maximum(rows, 67, n);
    if (i >= 0 && n >= 4 && rows[i].values[67] > 25.0f)
        scores[i][46] = scores[i][45] = 1.0f;
    i = maximum(rows, 68, players);
    if (i >= 0 && rows[i].values[68] > 4.0f &&
        util_ratio(rows[i].values[68], rows[i].values[0]) > 0.3f)
        scores[i][47] = 1.0f;
}

static int used(const MedalMatch *m, int slot, int player, int candidate) {
    for (int k = 0; k <= slot; k++) {
        int end = k == slot ? player : m->players;
        for (int i = 0; i < end; i++)
            if (m->medals[i][k] == candidate)
                return 1;
    }
    return 0;
}

void dfs_calcMedals(const MedalMatch *m) {
    if (m->participants <= 0)
        return;
    rates(m);
    MedalScores scores[14] = {0};
    score(m, scores);
    // Draw slot by slot. Failed later slots still advance the guest RNG.
    for (int slot = 0; slot < 3; slot++) {
        for (int i = 0; i < m->players; i++) {
            int *row = m->medals[i];
            row[slot] = -1;
            if (m->elapsed > 60.0f) {
                for (int tries = 0; row[slot] == -1 && tries < 24; tries++) {
                    int candidate = util_newrnd(m->seed, m->count) % 48;
                    if (scores[i][candidate] >= 1 && !used(m, slot, i, candidate) &&
                        (!slot || row[slot - 1] != -1))
                        row[slot] = candidate;
                }
            }
            if (m->participants == 1)
                row[slot] = util_newrnd(m->seed, m->count) % 10 == 0 && !slot ? 43 : -1;
            m->awards[i][slot] = row[slot] < 0 && slot ? 0 : m->name(m->guest, row[slot]);
        }
    }
    for (int i = 0; i < m->players; i++) {
        uint32_t *a = m->awards[i];
        if (a[0] == a[1])
            a[1] = 0;
        if (a[1] == a[2] || a[0] == a[2])
            a[2] = 0;
    }
}
