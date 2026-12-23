// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/** Count of level setup slots for each of the arcade and story sets. */
enum { LevelSetupCount = 29 };

/** One row of the guest level table. */
typedef struct {
    uint32_t name, id, tune, sky, glow, background;
} LevelEntry;

/** The guest level table with the callbacks that read names and numbers. */
typedef struct {
    void *context;
    const LevelEntry *entries;
    uint32_t (*name)(void *, uint32_t);
    int (*compare)(void *, uint32_t, uint32_t);
    int (*number)(void *, uint32_t);
} LevelTable;

/** The columns of the level table a caller can ask for. */
enum LevelField { LevelName, LevelTune, LevelSky, LevelGlow, LevelBackground };
uint32_t dfs_levelField(LevelTable table, uint32_t id, enum LevelField field);
uint32_t dfs_levelNumber(LevelTable table, uint32_t name);

/** The setup numbers of every level in arcade and story play plus the tileset one. */
typedef struct {
    uint32_t arcade[LevelSetupCount], story[LevelSetupCount], tileset;
} LevelSetups;
uint32_t dfs_setup(const LevelSetups *setups, uint32_t level, int story);
uint32_t dfs_levelSetup(const LevelSetups *setups, uint32_t level, int mode);

#ifdef __cplusplus
}
#endif
