// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t name, id, tune, sky, glow, background;
} LevelEntry;

typedef struct {
    void *context;
    const LevelEntry *entries;
    uint32_t (*name)(void *, uint32_t);
    int (*compare)(void *, uint32_t, uint32_t);
    int (*number)(void *, uint32_t);
} LevelTable;

enum LevelField { LevelName, LevelTune, LevelSky, LevelGlow, LevelBackground };
uint32_t dfs_levelField(LevelTable table, uint32_t id, enum LevelField field);
uint32_t dfs_levelNumber(LevelTable table, uint32_t name);

typedef struct {
    uint32_t arcade[29], story[29], tileset;
} LevelSetups;
uint32_t dfs_setup(const LevelSetups *setups, uint32_t level, int story);
uint32_t dfs_levelSetup(const LevelSetups *setups, uint32_t level, int mode);

#ifdef __cplusplus
}
#endif
