// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_lv_native.h"
extern "C" {
#include "g_world.h"
}
#include "g_text_native.h"

namespace {
/** Record offsets, sizes and limits of lv/lv.c. */
constexpr int kLevelCount = 37;
constexpr int kBossLevel = 100;
constexpr int kMmfileTuneOffset = 8;
} // namespace

/** The level table with the names of the language in play. */
LevelTable LvUnit::levels() {
    return {this, memory<LevelEntry>(globals.lvinfo, kLevelCount),
            [](void *self, uint32_t key) {
                auto &c = *static_cast<GuestCall *>(self);
                if (!c.globals.languages) {
                    return key;
                }
                return language_text(c, static_cast<uint32_t>(static_cast<int16_t>(key)));
            },
            [](void *self, uint32_t a, uint32_t b) {
                auto &c = *static_cast<GuestCall *>(self);
                return c.guestCall(c.globals.compare, a, b);
            },
            [](void *self, uint32_t a) {
                auto &c = *static_cast<GuestCall *>(self);
                return c.guestCall(c.globals.number, a);
            }};
}

/** Returns the number of a level by its name. */
void LvUnit::lvGetNumFromName() {
    result(dfs_levelNumber(levels(), arg(0)));
}

/** Returns the name of a level. */
void LvUnit::lvGetNameFromNum() {
    result(dfs_levelField(levels(), arg(0), LevelName));
}

/** Returns one column of the level in play. */
void LvUnit::levelField(LevelField field) {
    result(dfs_levelField(levels(), *memory<uint32_t>(globals.level), field));
}

/** Returns the prop of the sky. */
void LvUnit::lvGetSkyPropNum() {
    levelField(LevelSky);
}

/** Returns the texture of the glows. */
void LvUnit::lvGetGlowTexNum() {
    levelField(LevelGlow);
}

/** Returns the background colour. */
void LvUnit::lvGetBgCol() {
    levelField(LevelBackground);
}

/** Returns the music tune number of the current level. */
void LvUnit::lvGetTuneNum() {
    if (guestCall(globals.bossCheckParm, globals.soundOption)) {
        return result(0);
    }
    if (word(globals.level) != kBossLevel) {
        return levelField(LevelTune);
    }
    const auto info =
        static_cast<uint32_t>(guestCall(globals.mmfileGetInfo, word(globals.mmtempbuffer)));
    auto tune = memory<uint16_t>(info + kMmfileTuneOffset, 2);
    result(dfs_mapTune(tune[0], tune[1]));
}
