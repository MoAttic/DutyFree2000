// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_lvsetup_native.h"
extern "C" {
#include "g_world.h"
}
#include "g_challenge_native.h"
#include "g_cheats_native.h"
#include <algorithm>

namespace {
/** Record offsets, sizes and limits of lv/lvsetup.c. */
constexpr int kChallengeInlinePresetOffset = 28;
constexpr int kChallengeModeFlag = 32;
constexpr int kChallengePresetOffset = 24;
constexpr int kCheatFixedLoadout = 64;
constexpr int kCheatPresetLoadout = 128;
constexpr int kComboSlotCount = 5;
constexpr int kFixedLoadoutGun = 11;
constexpr int kGameModeSetup = 7;
constexpr int kGameModeStory = 6;
constexpr int kGunPresetBytes = 20;
constexpr int kPresetCheatIndex = 17;

/** Returns the guest address of one gun preset. */
uint32_t presetAddress(const GuestCall &c, uint32_t index) {
    return c.globals.gunpresets + index * kGunPresetBytes;
}

/** Fills the temporary combo slots with the fixed gun or the front end picks and returns them. */
uint32_t fillComboSlots(GuestCall &c, bool fixedLoadout) {
    auto slots = c.memory<int32_t>(c.globals.temporary, kComboSlotCount);
    for (uint32_t i = 0; i < kComboSlotCount; i++) {
        slots[i] =
            fixedLoadout ? kFixedLoadoutGun : c.guestCall(c.globals.frontmpgGetGunComboNum, i);
    }
    return c.globals.temporary;
}
} // namespace

/** Returns the gun combo list that applies to the current mode. */
uint32_t LvSetupUnit::combos() {
    const uint32_t mode = param(kParamModeIndex), level = word(globals.level);
    if (mode == kGameModeSetup) {
        if (cheats_in_use(*this) & kCheatFixedLoadout) {
            return fillComboSlots(*this, true);
        }
        if (cheats_in_use(*this) & kCheatPresetLoadout) {
            return presetAddress(*this, kPresetCheatIndex);
        }
        const LevelSetups all = setups();
        if (auto setup = dfs_levelSetup(&all, level, static_cast<int>(mode))) {
            return presetAddress(*this, word(setup + kWordBytes));
        }
    } else if (mode == kGameModeStory) {
        return presetAddress(*this,
                             static_cast<uint32_t>(dfs_storyPreset(static_cast<int>(level))));
    } else if (param(kParamFlagsIndex) & kChallengeModeFlag) {
        const int32_t id = sword(current_challenge(*this) + kChallengePresetOffset);
        return id >= 0 ? presetAddress(*this, static_cast<uint32_t>(id))
                       : current_challenge(*this) + kChallengeInlinePresetOffset;
    }
    return fillComboSlots(*this, false);
}

/** Returns the gun combo list of the level. */
void LvSetupUnit::lvGetGunComboNums() {
    result(combos());
}

/** Tells whether a gun combo is in the list of the level. */
void LvSetupUnit::lvIsValidGunCombo() {
    result(dfs_hasCombo(memory<int32_t>(combos(), kComboSlotCount), sarg(0)));
}

/** The setup numbers of every level in the edition. */
LevelSetups LvSetupUnit::setups() const {
    LevelSetups setups{};
    std::ranges::copy(globals.arcadeSetups, setups.arcade);
    std::ranges::copy(globals.storySetups, setups.story);
    setups.tileset = globals.tilesetSetup;
    return setups;
}

/** Returns the setup of a level in arcade play. */
void LvSetupUnit::lvGetARCADESetup() {
    const LevelSetups all = setups();
    result(dfs_setup(&all, arg(0), 0));
}

/** Returns the setup of a level in story play. */
void LvSetupUnit::lvGetSTORYSetup() {
    const LevelSetups all = setups();
    result(dfs_setup(&all, arg(0), 1));
}

/** Returns the setup of a level in the mode of the match. */
void LvSetupUnit::lvGetLevelSetup() {
    const LevelSetups all = setups();
    result(dfs_levelSetup(&all, arg(0), sparam(kParamModeIndex)));
}
