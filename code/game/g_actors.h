// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/** Slot counts and padding sizes of the guest score and navigation records. */
enum {
    ActorScoreReservedBytes = 20,
    ActorScoreLossSlots = 108,
    ActorScoreTailBytes = 4372,
    NavPositionAxes = 3
};

/** One character row of the guest score table. */
typedef struct {
    int32_t id;
    uint8_t reserved[ActorScoreReservedBytes];
    int32_t team, unused;
    int16_t losses[ActorScoreLossSlots];
    int32_t score;
    uint8_t tail[ActorScoreTailBytes];
} ActorScore;

/** The score table of a match with its rule mode and flags. */
typedef struct {
    ActorScore *rows;
    int count;
    uint32_t mode, flags;
} ScoreBoard;

/** One navigation pad with its room, hall and world position. */
typedef struct {
    int32_t ref;
    uint32_t flags;
    int16_t hall, room;
    float pos[NavPositionAxes], yaw;
} NavPad;

/** One navigation link between two pads with its travel cost. */
typedef struct {
    uint32_t flags;
    int32_t from, to, reserved;
    float cost;
} NavLink;

/** The search of a twin pad: where to look, which flags to require, which hall to skip. */
typedef struct {
    const float *pos;
    unsigned flags;
    int hall;
    float limit;
} NavTwinQuery;

int dfs_losses(ScoreBoard board, int id);
int dfs_kills(ScoreBoard board, const ActorScore *actor);
int dfs_score(ScoreBoard board, const ActorScore *actor);
int dfs_teamScore(ScoreBoard board, int team);
int dfs_headProp(unsigned body);
int dfs_headVisible(unsigned head, unsigned cheats);
int dfs_padIndex(const NavPad *pads, int n, int ref);
int dfs_linkIndex(const NavLink *links, int n, int a, int b, int enabled);
int dfs_hallCount(const NavPad *pads, int n, int hall);
int dfs_twin(const NavPad *pads, int n, const NavTwinQuery *query);
float dfs_direction(const float *a, const float *b);
int dfs_inCone(const float *from, const float *to, const float *axis, float threshold,
               int normalize);
int dfs_bestScore(unsigned condition, int score, int previous);
#ifdef __cplusplus
}
#endif
