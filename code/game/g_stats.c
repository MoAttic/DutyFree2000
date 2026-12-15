// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_stats.h"
#include "g_util.h"
#include <stddef.h>
#include <string.h>

_Static_assert(offsetof(LifeStats, medals) == 0x15c, "Unexpected life stats layout");

void dfs_lifeReset(LifeStats *life) {
    // The guest retains all 34 floating point durations.
    memset(life, 0, offsetof(LifeStats, duration));
    memset(&life->special, 0, sizeof *life - offsetof(LifeStats, special));
}

static int32_t sum(int32_t a, int32_t b, int32_t c) {
    return (int32_t)((uint32_t)a + b + c);
}

void dfs_lifeCombine(LifeStats *out, const LifeStats *a, const LifeStats *b, const LifeStats *c) {
    for (int i = 0; i < 9; ++i) {
        int32_t x = a->counts[i], y = b->counts[i], z = c->counts[i];
        if (i >= 4 && i <= 6) {
            int32_t best = x > y ? x : y;
            out->counts[i] = best > z ? best : z;
        } else
            out->counts[i] = sum(x, y, z);
    }
    for (int i = 0; i < 4; ++i)
        out->hits[i] = a->hits[i] + b->hits[i] + c->hits[i];
    for (int i = 0; i < 3; ++i)
        out->scores[i] = sum(a->scores[i], b->scores[i], c->scores[i]);
    for (int i = 0; i < 34; ++i) {
        out->uses[i] = sum(a->uses[i], b->uses[i], c->uses[i]);
        out->duration[i] = a->duration[i] + b->duration[i] + c->duration[i];
    }
    out->distance = a->distance + b->distance + c->distance;
    out->special = out->reserved = -1;
    memmove(out->medals, b->medals, sizeof out->medals);
}

float dfs_matchTime(int32_t frames, float period) {
    return util_cvtSW(frames) * period;
}

static void add(int32_t *x, float delta) {
    *x = util_cvtWS(util_cvtSW(*x) + delta);
}

void dfs_lifeAdd(LifeStats *life, const PlayerStats *row, int32_t frames, const int32_t *medals) {
    const float *v = row->values;
    life->counts[1] = sum(life->counts[1], frames, 0);
    add(&life->counts[2], v[0]);
    add(&life->counts[3], v[1]);
    for (int i = 4; i <= 6; i++)
        if (v[i + 1] > util_cvtSW(life->counts[i]))
            life->counts[i] = util_cvtWS(v[i + 1]);
    add(&life->counts[7], v[8]);
    add(&life->counts[8], v[9]);
    life->hits[0] += v[13];
    for (int i = 1; i < 4; i++)
        life->hits[i] += v[14 + i];
    add(&life->scores[0], v[23] - v[24]);
    add(&life->scores[1], v[24]);
    add(&life->scores[2], v[32]);
    for (int i = 0; i < 33; i++) {
        add(&life->uses[i], row->guns[i][0]);
        life->duration[i] += row->guns[i][3];
    }
    add(&life->uses[33], v[62]);
    life->duration[33] += v[63];
    add(&life->special, v[64]);
    life->distance += v[46];
    if (medals)
        for (int j = 0; j < 3; j++)
            if ((uint32_t)medals[j] < 48)
                life->medals[medals[j]] = 1;
}

void dfs_calculateStats(PlayerStats *row, float seconds) {
    float *v = row->values;
    v[10] = v[8] ? v[9] / v[8] : 0;
    v[11] = v[8] ? (v[8] - v[9]) / v[8] : 1;
    const int parts[] = {13, 15, 16, 17, 12};
    for (int i = 0; i < 5; i++)
        v[18 + i] = v[9] ? v[parts[i]] / v[9] : 0;
    float best = 0, total = 0;
    int index = 0, value = 0;
    for (int i = 0; i < 33; i++) {
        if (row->guns[i][3] > best) {
            index = i;
            best = row->guns[i][3];
            value = util_cvtWS(row->guns[i][0]);
        }
        total += row->guns[i][4];
    }
    if (v[63] > best) {
        index = 33;
        value = util_cvtWS(v[62]);
    }
    v[43] = index;
    v[44] = util_cvtSW(value);
    v[45] = v[8] > 0 ? v[44] / v[8] : 0;
    v[59] = total / (seconds ? seconds : 0.1f);
}

static void streak(PlayerStats *p, float time) {
    if (p->streak)
        p->cursor = (p->cursor + 1) % 20;
    p->times[p->cursor] = time;
    p->streak = sum(p->streak, 1, 0);
    int recent = 0;
    for (int i = 0; i < 20 && i < p->streak; i++)
        recent += p->times[(p->cursor + 20 - i) % 20] > time - 3;
    if (!p->chain)
        p->chain = 1;
    if (time < p->last + 2)
        p->chain = sum(p->chain, 1, 0);
    p->last = time;
    if (util_cvtSW(p->streak) > p->values[5])
        p->values[5] = util_cvtSW(p->streak);
    if (recent > p->values[6])
        p->values[6] = recent;
    if (util_cvtSW(p->chain) > p->values[7])
        p->values[7] = util_cvtSW(p->chain);
}

void dfs_kill(PlayerStats *from, PlayerStats *to, float *deaths, float *kills, float *gun,
              int special, int suicide, float time) {
    if (to)
        to->values[1]++;
    if (from) {
        from->values[0]++;
        if (to) {
            (*deaths)++;
            (*kills)++;
        }
        if (gun)
            (*gun)++;
        if (special)
            from->values[64]++;
    }
    if (to) {
        to->streak = to->chain = to->cursor = 0;
        to->values[suicide ? 2 : 4]++;
    }
    if (from && !suicide) {
        from->values[3]++;
        streak(from, time);
    }
    if (to) {
        float *v = to->values;
        if (v[65] < v[66])
            v[66] = v[65];
        if (v[65] > v[67])
            v[67] = v[65];
        v[65] = 0;
    }
}

void dfs_bodyHit(PlayerStats *from, PlayerStats *to, uint32_t part) {
    if (from && part < 18)
        from->values[part < 3 ? 15 : part < 11 ? 16 : part == 11 ? 13 : 17]++;
    if (to && part == 11)
        to->values[27]++;
}

int dfs_awardCount(const int32_t *awards) {
    return (awards[0] != 0) + (awards[1] != 0) + (awards[2] != 0);
}
