// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_actors.h"
#include <math.h>

/** Byte sizes the guest uses for its score and navigation records. */
enum { kActorScoreBytes = 4624, kNavPadBytes = 28, kNavLinkBytes = 20 };

/** Score modes and the flag bit that change how a row is counted. */
enum {
    kScoreFlagSubtractSelf = 16,
    kScoreModeKills = 3,
    kScoreModeFirstStored = 1,
    kScoreModeLastStored = 7
};

/** Body numbers that open a gap in the prop numbering, and the head prop numbering base. */
enum {
    kBodyGapFirst = 25,
    kBodyGapSecond = 39,
    kBodyGapThird = 59,
    kBodyHiddenFirst = 65,
    kBodyHiddenLast = 68,
    kBodyLimit = 72,
    kHeadPropBase = 431,
    kHiddenBodyRun = 4
};

/** The cheat bit and head numbers that keep a head on screen. */
enum {
    kCheatShowHeads = 0x4000,
    kHeadRangeFirst = 40,
    kHeadRangeLast = 49,
    kHeadSingleA = 60,
    kHeadSingleB = 61,
    kHeadSingleC = 64
};

/** Highest condition number that compares for greater than. */
enum { kLastGreaterCondition = 4 };

/** Widest distance at which a pad counts as the twin of another. */
static const float kTwinMaxDistance = 3.5f;

_Static_assert(sizeof(ActorScore) == kActorScoreBytes, "character stride");
_Static_assert(sizeof(NavPad) == kNavPadBytes && sizeof(NavLink) == kNavLinkBytes,
               "navigation strides");

/** Sums the losses every row has recorded against one character id. */
int dfs_losses(ScoreBoard board, int id) {
    int sum = 0;
    for (int i = 0; i < board.count; ++i) {
        sum += board.rows[i].losses[id];
    }
    return sum;
}

/** Counts the kills of a character against the other teams, minus self losses when flagged. */
int dfs_kills(ScoreBoard board, const ActorScore *actor) {
    int sum = 0;
    for (int i = 0; i < board.count; ++i) {
        if (board.rows[i].team != actor->team) {
            sum += actor->losses[i];
        }
    }
    return board.flags & kScoreFlagSubtractSelf ? sum - dfs_losses(board, actor->id) : sum;
}

/** Gives the score a character shows under the current match mode. */
int dfs_score(ScoreBoard board, const ActorScore *actor) {
    if (board.mode == kScoreModeKills) {
        return dfs_kills(board, actor);
    }
    return board.mode >= kScoreModeFirstStored && board.mode <= kScoreModeLastStored ? actor->score
                                                                                     : 0;
}

/** Adds up the scores of every row on one team. */
int dfs_teamScore(ScoreBoard board, int team) {
    uint32_t score = 0;
    for (int i = 0; i < board.count; ++i) {
        if (board.rows[i].team == team) {
            score += (uint32_t)dfs_score(board, board.rows + i);
        }
    }
    return (int32_t)score;
}

/** Maps a body number to its head prop number. The body numbers skip unused slots. */
int dfs_headProp(unsigned body) {
    const int gap = body == kBodyGapFirst || body == kBodyGapSecond || body == kBodyGapThird;
    const int hidden = body >= kBodyHiddenFirst && body <= kBodyHiddenLast;
    if (gap || hidden || body > kBodyLimit) {
        return -1;
    }
    return kHeadPropBase + (int)body - (body > kBodyGapFirst) - (body > kBodyGapSecond) -
           (body > kBodyGapThird) - kHiddenBodyRun * (body > kBodyHiddenLast);
}

/** Tells whether a head stays visible given the cheat bits. */
int dfs_headVisible(unsigned head, unsigned cheats) {
    const int ranged = head >= kHeadRangeFirst && head <= kHeadRangeLast;
    const int single = head == kHeadSingleA || head == kHeadSingleB || head == kHeadSingleC;
    return (cheats & kCheatShowHeads) || ranged || single;
}

/** Finds the table index of the pad with one external reference, or minus one. */
int dfs_padIndex(const NavPad *pads, int n, int ref) {
    for (int i = 0; i < n; ++i) {
        if (pads[i].ref == ref) {
            return i;
        }
    }
    return -1;
}

/** Finds the table index of the link between two pads, or minus one. */
int dfs_linkIndex(const NavLink *links, int n, int a, int b, int enabled) {
    for (int i = 0; i < n; ++i) {
        const NavLink *link = links + i;
        if (enabled && !(link->flags & 1)) {
            continue;
        }
        const int forward = link->from == a && link->to == b;
        const int backward = link->from == b && link->to == a;
        if (forward || backward) {
            return i;
        }
    }
    return -1;
}

/** Counts the enabled pads of one hall. */
int dfs_hallCount(const NavPad *pads, int n, int hall) {
    int count = 0;
    for (int i = 0; i < n; ++i) {
        if (pads[i].hall == hall) {
            count += (int)(pads[i].flags & 1u);
        }
    }
    return count;
}

/** Takes the dot product of two three component vectors. */
float dfs_direction(const float *a, const float *b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

/** Gives the length of a three component vector. */
static float distance3(const float *d) {
    return sqrtf(dfs_direction(d, d));
}

/** Finds the nearest pad outside one hall that carries the flags and lies within the limit. */
int dfs_twin(const NavPad *pads, int n, const NavTwinQuery *query) {
    int best = -1;
    float limit = query->limit;
    for (int i = 0; i < n; ++i) {
        if (!(pads[i].flags & query->flags) || pads[i].hall == query->hall) {
            continue;
        }
        float d[NavPositionAxes];
        for (int j = 0; j < NavPositionAxes; ++j) {
            d[j] = pads[i].pos[j] - query->pos[j];
        }
        float distance = distance3(d);
        if (distance < limit && distance < kTwinMaxDistance) {
            best = i;
            limit = distance;
        }
    }
    return best;
}

/** Tells whether the direction between two points lies inside a cone around an axis. */
int dfs_inCone(const float *from, const float *to, const float *axis, float threshold,
               int normalize) {
    float d[NavPositionAxes];
    for (int i = 0; i < NavPositionAxes; ++i) {
        d[i] = to[i] - from[i];
    }
    if (normalize) {
        float inv = 1.0f / distance3(d);
        for (int i = 0; i < NavPositionAxes; ++i) {
            d[i] *= inv;
        }
    }
    return dfs_direction(d, axis) > threshold;
}

/** Compares a new score with the previous best under one of the guest condition codes. */
int dfs_bestScore(unsigned condition, int score, int previous) {
    if (condition < 2) {
        return score < previous;
    }
    if (condition == 2) {
        return score == previous;
    }
    return condition <= kLastGreaterCondition && score > previous;
}
