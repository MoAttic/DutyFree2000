// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_native.h"

/** Named numbers of the world routines: record offsets, strides, cheat bits and table sizes. */
namespace {
constexpr int kActorAttachedOffset = 0x11c0;
constexpr uint32_t kActorStrideBytes = 0x1210u;
constexpr int kAttachedBulletCount = 20;
constexpr int kBossLevel = 100;
constexpr int kBoxFloatCount = 6;
constexpr int kBulletFlareOffset = 208;
constexpr int kBulletGlowOffset = 204;
constexpr int kBulletOwnerOffset = 108;
constexpr int kBulletPropAltOffset = 116;
constexpr int kBulletPropOffset = 112;
constexpr int kBulletSmokeOffset = 144;
constexpr int kBulletSparkOffset = 140;
constexpr int kBulletTrailOffset = 96;
constexpr int kChallengeDefBytes = 64;
constexpr int kChallengeInlinePresetOffset = 28;
constexpr int kChallengeModeFlag = 32;
constexpr int kChallengePresetOffset = 24;
constexpr int kChallengeRankOffset = 48;
constexpr int kCheatDecalMask = 16;
constexpr int kCheatFixedLoadout = 64;
constexpr int kCheatPresetLoadout = 128;
constexpr int kComboSlotCount = 5;
constexpr int kFixedLoadoutGun = 11;
constexpr int kGameModeSetup = 7;
constexpr int kGameModeStory = 6;
constexpr int kGunPresetBytes = 20;
constexpr int kMmfileTuneOffset = 8;
constexpr int kParamChallengeIndex = 17;
constexpr int kParamFlagsIndex = 20;
constexpr int kParamModeIndex = 18;
constexpr int kParticleActiveOffset = 20;
constexpr int kPresetCheatIndex = 17;
constexpr int kPropKindMoving = 256;
constexpr int kPropKindOffset = 8;
constexpr int kPropRoomOffset = 12;
constexpr int kRankScoreOffset = 16;
constexpr int kSinTableEntries = 2048;
constexpr int kWindFloatCount = 13;
constexpr int kWindPositionalFloats = 16;
} // namespace

/** Reads one word of guest memory, whatever type the guest or a native routine wrote there. */
uint32_t Call::word(uint32_t address) const {
    uint32_t value;
    std::memcpy(&value, memory<uint32_t>(address), sizeof value);
    return value;
}
/** Returns the cheats that are allowed, selected and unlocked. */
uint32_t Call::cheats() const {
    return word(globals.allowedcheats) & word(globals.selectedcheats) &
           word(globals.unlockedcheats);
}
/** Reads one entry of the game parameters. */
uint32_t Call::param(unsigned i) const {
    return word(globals.game_params + i * kWordBytes);
}
/** Returns the guest address of the current challenge definition. */
uint32_t Call::challenge() const {
    return globals.challengedefs + param(kParamChallengeIndex) * kChallengeDefBytes;
}

/** Returns the rank shown for the current game mode. */
void Call::gameModeDisplayRank() {
    int rank = dfs_rank(sparam(kParamModeIndex), sparam(kParamChallengeIndex),
                        sparam(kParamFlagsIndex) & kChallengeModeFlag);
    result(rank < 0 ? sword(word(challenge() + kChallengeRankOffset) + kRankScoreOffset) >= 0
                    : rank);
}

/** Returns the music tune number of the current level. */
void Call::lvGetTuneNum() {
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

namespace {
/** Returns the guest address of one gun preset. */
uint32_t presetAddress(const Call &c, uint32_t index) {
    return c.globals.gunpresets + index * kGunPresetBytes;
}

/** Fills the temporary combo slots with the fixed gun or the front end picks and returns them. */
uint32_t fillComboSlots(Call &c, bool fixedLoadout) {
    auto slots = c.memory<int32_t>(c.globals.temporary, kComboSlotCount);
    for (uint32_t i = 0; i < kComboSlotCount; i++) {
        slots[i] =
            fixedLoadout ? kFixedLoadoutGun : c.guestCall(c.globals.frontmpgGetGunComboNum, i);
    }
    return c.globals.temporary;
}
} // namespace

/** Returns the gun combo list that applies to the current mode. */
uint32_t Call::combos() {
    const uint32_t mode = param(kParamModeIndex), level = word(globals.level);
    if (mode == kGameModeSetup) {
        if (cheats() & kCheatFixedLoadout) {
            return fillComboSlots(*this, true);
        }
        if (cheats() & kCheatPresetLoadout) {
            return presetAddress(*this, kPresetCheatIndex);
        }
        if (auto setup = dfs_levelSetup(&globals.setups, level, static_cast<int>(mode))) {
            return presetAddress(*this, word(setup + kWordBytes));
        }
    } else if (mode == kGameModeStory) {
        return presetAddress(*this,
                             static_cast<uint32_t>(dfs_storyPreset(static_cast<int>(level))));
    } else if (param(kParamFlagsIndex) & kChallengeModeFlag) {
        const int32_t id = sword(challenge() + kChallengePresetOffset);
        return id >= 0 ? presetAddress(*this, static_cast<uint32_t>(id))
                       : challenge() + kChallengeInlinePresetOffset;
    }
    return fillComboSlots(*this, false);
}

/** Returns the gun combo list of the level. */
void Call::lvGetGunComboNums() {
    result(combos());
}
/** Tells whether a gun combo is in the list of the level. */
void Call::lvIsValidGunCombo() {
    result(dfs_hasCombo(memory<int32_t>(combos(), kComboSlotCount), sarg(0)));
}

/** Computes the wind vector at a position or from the global weather. */
void Call::wind(float *out) {
    bool positional = globals.g_SinTable != 0;
    const uint32_t wind_floats = positional ? kWindPositionalFloats : kWindFloatCount;
    float *const position = positional ? memory<float>(arg(0), kVec3Count) : nullptr;
    float *const weather = memory<float>(globals.weather, wind_floats);
    dfs_wind(out, position, weather,
             positional ? memory<float>(globals.g_SinTable, kSinTableEntries) : nullptr);
}
/** Writes the wind vector at a position. */
void Call::weatherGetWindAtPosition() {
    wind(memory<float>(arg(2), kVec3Count));
}
/** Returns the strength of the wind along a direction. */
void Call::weatherCalcWindStrengthInDir() {
    float vector[kVec3Count];
    wind(vector);
    ctx->f[0] =
        dfs_strength(vector, globals.g_SinTable ? memory<float>(arg(2), kVec3Count) : nullptr);
}
/** Returns the room a decal on a prop belongs to. */
void Call::decalGetRoomFromProp() {
    result(word(arg(0) + kPropKindOffset) == kPropKindMoving ? word(globals.s_MovingPropRoom)
                                                             : word(arg(0) + kPropRoomOffset));
}
/** Chooses the texture, scale and colour of a bullet decal. */
void Call::decalGetBulletTexScaleCol() {
    const DecalOutput out = {memory<uint32_t>(arg(1)), memory<float>(arg(2)),
                             memory<uint32_t>(arg(kArg3))};
    const DecalRandom rng = {seed(), count()};
    dfs_decalStyle(arg(0), static_cast<int>(cheats() & kCheatDecalMask), &out, &rng);
}

namespace {
/** Clears a bullet from the attached bullet list of its owner. */
void detachFromOwner(Call &c, uint32_t address, int32_t owner) {
    auto attached = c.memory<uint32_t>(c.word(c.globals.chrinfo) +
                                           static_cast<uint32_t>(owner) * kActorStrideBytes +
                                           kActorAttachedOffset,
                                       kAttachedBulletCount);
    for (int i = 0; i < kAttachedBulletCount; i++) {
        if (attached[i] == address) {
            attached[i] = 0;
        }
    }
}

/** Releases the effect a bullet holds in one slot and clears the slot. */
void releaseBulletSlot(Call &c, uint32_t address, uint32_t offset) {
    auto slot = c.memory<uint32_t>(address + offset);
    if (!*slot) {
        return;
    }
    if (offset == kBulletGlowOffset || offset == kBulletFlareOffset) {
        *c.memory<int32_t>(*slot + kParticleRateOffset) = dfs_particleRate(c.localPlayers(), 0);
        *c.memory<uint32_t>(*slot + kParticleActiveOffset) = 0;
    } else {
        c.guestCall(offset == kBulletPropOffset || offset == kBulletPropAltOffset
                        ? c.globals.particleFree
                        : c.globals.propDelete,
                    *slot);
    }
    *slot = 0;
}
} // namespace

/** Detaches a bullet from its owner, its effects and the bullet lists. */
void Call::disconnect() {
    uint32_t base = word(globals.bullets), address = base + arg(0) * BulletStride;
    auto node = memory<BulletLinks>(address + kWordBytes);
    const int32_t owner = sword(address + kBulletOwnerOffset);
    if (owner >= 0) {
        detachFromOwner(*this, address, owner);
    }
    for (uint32_t offset : std::initializer_list<uint32_t>{
             kBulletTrailOffset, kBulletSmokeOffset, kBulletSparkOffset, kBulletGlowOffset,
             kBulletFlareOffset, kBulletPropOffset, kBulletPropAltOffset}) {
        releaseBulletSlot(*this, address, offset);
    }
    auto links = [&](int32_t i) {
        return i < 0 ? nullptr
                     : memory<BulletLinks>(word(globals.bullets) + kWordBytes +
                                           (uint32_t)i * BulletStride);
    };
    dfs_unlinkBullet(node, links(node->prev), links(node->next),
                     memory<int32_t>(globals.head + arg(1) * kWordBytes),
                     memory<int32_t>(globals.tail + arg(1) * kWordBytes));
}

/** Returns the room views of one player starting at a room. */
RoomView *Call::views(uint32_t player, uint32_t room, uint32_t n) {
    return memory<RoomView>(word(globals.roomdata + player * kWordBytes) + room * kRoomViewBytes,
                            n);
}
/** Tells whether a room is visible to the current player. */
void Call::isroomvisible() {
    result(dfs_visible(views(word(word(globals.currentplayer)), arg(0), 1)));
}
/** Tells whether any local player can see a room. */
void Call::isRoomVisibleByAnyPlayer() {
    const uint32_t players = word(globals.local_count);
    for (uint32_t i = 0; i < players; i++) {
        if (dfs_visible(views(i, arg(0), 1))) {
            return result(1);
        }
    }
    result(0);
}
/** Marks which rooms a player sees and tells whether any is visible. */
void Call::bgIsAnyRoomsVisibleByPlayer() {
    const int32_t n = sword(globals.bgNumRooms);
    const auto count = static_cast<uint32_t>(n);
    result(n > 0 && dfs_anyVisible(views(arg(1), 1, count), memory<int32_t>(arg(0), count), n));
}
/** Returns the level room records from the first room on. */
WorldRoom *Call::rooms(uint32_t n) {
    return memory<WorldRoom>(word(globals.levelrooms) + kWorldRoomBytes, n);
}
/** Counts the rooms whose bounds overlap a box. */
void Call::bgRoomBBIntersectionNumRooms() {
    const int32_t n = sword(globals.bgNumRooms);
    if (n <= 0) {
        return result(0);
    }
    auto box = memory<float>(arg(0), kBoxFloatCount);
    result(
        dfs_roomIntersections(rooms(static_cast<uint32_t>(n)), n, box, box + kVec3Count, nullptr));
}
/** Fills the room array from the bounds in the float registers. */
void Call::bgCalcRoomArray() {
    const int32_t n = sword(globals.bgNumRooms);
    if (n <= 0) {
        return;
    }
    float min[] = {ctx->f[kFpArg0], ctx->f[kFpArg2], ctx->f[kFpArg4]},
          max[] = {ctx->f[kFpArg1], ctx->f[kFpArg3], ctx->f[kFpArg5]};
    const auto count = static_cast<uint32_t>(n);
    dfs_roomIntersections(rooms(count), n, min, max, memory<int32_t>(arg(0), count));
}
