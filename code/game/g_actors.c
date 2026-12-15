// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_actors.h"
#include <math.h>

_Static_assert(sizeof(ActorScore) == 4624, "character stride");
_Static_assert(sizeof(NavPad) == 28 && sizeof(NavLink) == 20, "navigation strides");

int dfs_losses(ScoreBoard board, int id) {
    int sum = 0;
    for (int i = 0; i < board.count; ++i)
        sum += board.rows[i].losses[id];
    return sum;
}

int dfs_kills(ScoreBoard board, const ActorScore *actor) {
    int sum = 0;
    for (int i = 0; i < board.count; ++i)
        if (board.rows[i].team != actor->team)
            sum += actor->losses[i];
    return board.flags & 16 ? sum - dfs_losses(board, actor->id) : sum;
}

int dfs_score(ScoreBoard board, const ActorScore *actor) {
    if (board.mode == 3)
        return dfs_kills(board, actor);
    return board.mode >= 1 && board.mode <= 7 ? actor->score : 0;
}

int dfs_teamScore(ScoreBoard board, int team) {
    uint32_t score = 0;
    for (int i = 0; i < board.count; ++i)
        if (board.rows[i].team == team)
            score += dfs_score(board, board.rows + i);
    return (int32_t)score;
}

// The prop numbers are consecutive. The body numbers skip unused slots.
int dfs_headProp(unsigned body) {
    if (body == 25 || body == 39 || body == 59 || (body >= 65 && body <= 68) || body > 72)
        return -1;
    return 431 + body - (body > 25) - (body > 39) - (body > 59) - 4 * (body > 68);
}

int dfs_headVisible(unsigned head, unsigned cheats) {
    return (cheats & 0x4000) || (head >= 40 && head <= 49) || head == 60 || head == 61 ||
           head == 64;
}

int dfs_padIndex(const NavPad *pads, int n, int ref) {
    for (int i = 0; i < n; ++i)
        if (pads[i].ref == ref)
            return i;
    return -1;
}

int dfs_linkIndex(const NavLink *links, int n, int a, int b, int enabled) {
    for (int i = 0; i < n; ++i) {
        const NavLink *link = links + i;
        if (enabled && !(link->flags & 1))
            continue;
        if ((link->from == a && link->to == b) || (link->from == b && link->to == a))
            return i;
    }
    return -1;
}

int dfs_hallCount(const NavPad *pads, int n, int hall) {
    int count = 0;
    for (int i = 0; i < n; ++i)
        if (pads[i].hall == hall)
            count += pads[i].flags & 1;
    return count;
}

float dfs_direction(const float *a, const float *b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static float distance3(const float *d) {
    return sqrtf(dfs_direction(d, d));
}

int dfs_twin(const NavPad *pads, int n, const float *pos, unsigned flags, int hall, float limit) {
    int best = -1;
    for (int i = 0; i < n; ++i) {
        if (!(pads[i].flags & flags) || pads[i].hall == hall)
            continue;
        float d[3];
        for (int j = 0; j < 3; ++j)
            d[j] = pads[i].pos[j] - pos[j];
        float distance = distance3(d);
        if (distance < limit && distance < 3.5f) {
            best = i;
            limit = distance;
        }
    }
    return best;
}

int dfs_inCone(const float *from, const float *to, const float *axis, float threshold,
               int normalize) {
    float d[3];
    for (int i = 0; i < 3; ++i)
        d[i] = to[i] - from[i];
    if (normalize) {
        float inv = 1.0f / distance3(d);
        for (int i = 0; i < 3; ++i)
            d[i] *= inv;
    }
    return dfs_direction(d, axis) > threshold;
}

int dfs_bestScore(unsigned condition, int score, int previous) {
    if (condition < 2)
        return score < previous;
    if (condition == 2)
        return score == previous;
    return condition <= 4 && score > previous;
}
