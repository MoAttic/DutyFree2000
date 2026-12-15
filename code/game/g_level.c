// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_level.h"

// The guest table spans 0x378 bytes, including its terminator.
uint32_t dfs_levelField(LevelTable table, uint32_t id, enum LevelField field) {
    for (int i = 0; i < 37; ++i) {
        const LevelEntry *row = table.entries + i;
        uint32_t name = table.name(table.context, row->name);
        if (!name)
            break;
        if (row->id != id)
            continue;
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
    if (field == LevelName || field == LevelTune)
        return 0;
    return field == LevelBackground ? 0xff000080u : UINT32_MAX;
}

uint32_t dfs_levelNumber(LevelTable table, uint32_t name) {
    for (int i = 0; i < 37; ++i) {
        const LevelEntry *row = table.entries + i;
        uint32_t candidate = table.name(table.context, row->name);
        if (!candidate)
            break;
        if (!table.compare(table.context, name, candidate))
            return row->id;
    }
    return table.number(table.context, name);
}

uint32_t dfs_setup(const LevelSetups *setups, uint32_t level, int story) {
    if (level == 100 && !story)
        return setups->tileset;
    if (level >= 29)
        return 0;
    return story ? setups->story[level] : setups->arcade[level];
}

uint32_t dfs_levelSetup(const LevelSetups *setups, uint32_t level, int mode) {
    return dfs_setup(setups, level, mode == 7 && level != 1);
}
