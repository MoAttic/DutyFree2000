// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_level.h"

/** Level table size, the tileset level, the story mode number and the story exception level. */
enum { kLevelTableEntries = 37, kTilesetLevel = 100, kStoryMode = 7, kStoryExceptionLevel = 1 };

/** Background colour that a level without a table row gets. */
static const uint32_t kDefaultBackground = 0xff000080u;

/** Reads one column of the level row with a given id. The guest table spans 0x378 bytes. */
uint32_t dfs_levelField(LevelTable table, uint32_t id, enum LevelField field) {
    for (int i = 0; i < kLevelTableEntries; ++i) {
        const LevelEntry *row = table.entries + i;
        uint32_t name = table.name(table.context, row->name);
        if (!name) {
            break;
        }
        if (row->id != id) {
            continue;
        }
        switch (field) {
        case LevelTune:
            return row->tune;
        case LevelName:
            return name;
        case LevelSky:
            return row->sky;
        case LevelGlow:
            return row->glow;
        case LevelBackground:
            return row->background;
        }
    }
    if (field == LevelName || field == LevelTune) {
        return 0;
    }
    return field == LevelBackground ? kDefaultBackground : UINT32_MAX;
}

/** Finds the number of the level with a given name, asking the guest when the table has none. */
uint32_t dfs_levelNumber(LevelTable table, uint32_t name) {
    for (int i = 0; i < kLevelTableEntries; ++i) {
        const LevelEntry *row = table.entries + i;
        uint32_t candidate = table.name(table.context, row->name);
        if (!candidate) {
            break;
        }
        if (!table.compare(table.context, name, candidate)) {
            return row->id;
        }
    }
    return (uint32_t)table.number(table.context, name);
}

/** Reads the setup number of a level in arcade or story play. */
uint32_t dfs_setup(const LevelSetups *setups, uint32_t level, int story) {
    if (level == kTilesetLevel && !story) {
        return setups->tileset;
    }
    if (level >= LevelSetupCount) {
        return 0;
    }
    return story ? setups->story[level] : setups->arcade[level];
}

/** Reads the setup number of a level for a game mode. */
uint32_t dfs_levelSetup(const LevelSetups *setups, uint32_t level, int mode) {
    return dfs_setup(setups, level, mode == kStoryMode && level != kStoryExceptionLevel);
}
