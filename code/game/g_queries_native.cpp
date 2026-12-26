// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_native.h"
extern "C" {
#include "g_queries.h"
}
#include <optional>

/** Named numbers of the query routines: record offsets, strides, id ranges and flag bits. */
namespace {
constexpr int kAnimRangeLength = 11;
constexpr int kAnimRangeLengthC = 32;
constexpr int kAnimRangeStartA = 3;
constexpr int kAnimRangeStartB = 113;
constexpr int kAnimRangeStartC = 443;
constexpr int kAnimShiftC = 38;
constexpr int kAnimSlot1CompleteOffset = 152;
constexpr int kAnimSlot1Offset = 96;
constexpr int kAnimSlot2CompleteOffset = 216;
constexpr int kAnimSlot2Offset = 160;
constexpr int kAnimSpeedOffset = 140;
constexpr int kAnimStateFlagOffset = 12;
constexpr int kAnimStateOffset = 88;
constexpr int kChallengeConditionBytes = 20;
constexpr int kChallengeConditionCountOffset = 20;
constexpr int kChallengeConditionsOffset = 16;
constexpr int kChallengeDefBytes = 64;
constexpr int kCheatDefCount = 15;
constexpr int kCheatDefWordCount = 3;
constexpr int kCheatsBlockedFlags = 0x2020;
constexpr int kChrAnimOffset = 32;
constexpr int kChrBodyOffset = 352;
constexpr int kChrVariantOffset = 344;
constexpr int kConditionScoreFlag = 8;
constexpr int kConditionTimeOffset = 16;
constexpr int kFirstRoomProp = 513;
constexpr int kFloorFlatFlag = 0x100000;
constexpr int kFloorMaskOffset = 4;
constexpr int kFloorVertexOffset = 8;
constexpr int kGlassResource = 4;
constexpr int kMatrixBytes = 64;
constexpr int kModeAnyMask = 3;
constexpr int kModelListOffset = 12;
constexpr int kOverrideClearedCount = 5;
constexpr int kOverrideClearedFirst = 3;
constexpr int kOverrideFieldCount = 8;
constexpr int kOverrideStatesOffset = 296;
constexpr int kParamFlagsIndex = 20;
constexpr int kParamModeIndex = 18;
constexpr int kPartBytes = 80;
constexpr uint32_t kPartBytesUnsigned = 80u;
constexpr int kPartHeaderBytes = 5;
constexpr int kPartLeafKind = 3;
constexpr int kPartLeftChild = 3;
constexpr int kPartPrimaryListOffset = 8;
constexpr int kPartRightChild = 4;
constexpr int kPartSecondaryListOffset = 12;
constexpr int kPartWordCount = 20;
constexpr int kPortalBoxBytes = 48;
constexpr int kPropEntryBytes = 28;
constexpr int kRoomBoxBytes = 48;
constexpr int kSubTargetOffset = 8;
constexpr int kTextureEntryBytes = 24;
constexpr int kTextureEntryFlagsOffset = 20;
constexpr int kTileBaseOffset = 32;
constexpr int kTilePortalCountOffset = 20;
constexpr int kTileRoomCountOffset = 16;
constexpr int kTileSealOffset = 52;
constexpr int kTileTextureBaseOffset = 40;
constexpr int kTileVolumeCountOffset = 28;
constexpr int kTileVolumesOffset = 12;
constexpr int kVolumeBytes = 44;
constexpr int kWallBoxOffset = 24;
constexpr int kWallsResource = 3;
constexpr uint32_t kWorldRoomMinOffset = offsetof(WorldRoom, min);
} // namespace

namespace {
/** Reads one resource pointer of the level room the call names. */
uint32_t resource(const Call &c, unsigned field) {
    return c.memory<WorldRoom>(c.word(c.globals.levelrooms) + c.arg(0) * kWorldRoomBytes)
        ->resources[field];
}

/** Collects the rooms whose boxes overlap a query box into a guest array up to a limit. */
uint32_t intersections(const Call &c, QueryBox kind) {
    uint32_t count = 0;
    const uint32_t n = c.word(c.globals.bgNumRooms);
    auto query = c.memory<SceneBounds>(c.arg(0));
    for (uint32_t i = 1; i <= n; ++i) {
        const uint32_t wall_offset = kind == WallBox ? uint32_t{kWallBoxOffset} : 0u;
        uint32_t p = kind == RoomBox
                         ? c.word(c.globals.levelrooms) + i * kWorldRoomBytes + kWorldRoomMinOffset
                         : c.word(c.globals.roombb) + i * kRoomBoxBytes + wall_offset;
        if (dfs_intersects(c.memory<SceneBounds>(p), query, kind)) {
            *c.memory<int32_t>(c.arg(1) + kWordBytes * count++) = static_cast<int32_t>(i);
            if (count == c.arg(2)) {
                break;
            }
        }
    }
    return count;
}

/** Applies one modelview stack operation chosen by the mode bits. */
void modelview(Call &c, uint32_t source, unsigned mode) {
    auto &pos = *c.memory<uint32_t>(c.globals.animMTX_stackpos);
    auto &offset = *c.memory<uint32_t>(c.globals.animMTX_offset);
    auto base = c.globals.animMTX + pos * kMatrixBytes;
    auto out = c.memory<Call::Row>(base + ((mode & kModeAnyMask) ? kMatrixBytes : 0), kVec4Count);
    auto in = c.memory<Call::Row>(source, kVec4Count);
    if (mode & 2) {
        dfs_modelview(out, c.memory<Call::Row>(base, kVec4Count), in);
    } else {
        std::memmove(out, in, kMatrixBytes);
    }
    if (mode & 1) {
        ++pos;
        offset = 0;
    } else if (mode & 2) {
        offset = 1;
    }
}

/** Tells whether the current animation of a character matches an id in a slot. */
int matches(const Call &c, int slot) {
    auto chr = c.arg(0), id = c.arg(1), sub = c.word(chr + kChrBodyOffset),
         cur = c.word(chr + kChrAnimOffset);
    const bool holder = slot || sub;
    const bool ranged =
        id - kAnimRangeStartA < kAnimRangeLength || id - kAnimRangeStartB < kAnimRangeLength;
    if (holder && !c.word(sub + kSubTargetOffset) && ranged) {
        id += c.word(chr + kChrVariantOffset) * kAnimRangeLength;
    }
    if (id - kAnimRangeStartC < kAnimRangeLengthC &&
        c.word(c.word(cur + kAnimStateOffset) + kAnimStateFlagOffset) == 1) {
        id += kAnimShiftC;
    }
    if (slot != 2 && c.word(cur + kAnimSlot1Offset) == id) {
        return true;
    }
    return slot != 1 && c.word(cur + kAnimSlot2Offset) == id;
}

/** Adds a texture offset to every texture entry of a model part and its children. */
void textures(Call &c, uint32_t base, uint32_t index, uint32_t offset) {
    auto part = base + index * kPartBytes;
    for (int field : {kPartPrimaryListOffset, kPartSecondaryListOffset}) {
        auto p = c.word(part + static_cast<uint32_t>(field));
        for (; p && int32_t(c.word(p + kTextureEntryFlagsOffset)) >= 0; p += kTextureEntryBytes) {
            auto &value = *c.memory<uint32_t>(p);
            if (int32_t(value) >= 0) {
                value += offset;
            }
        }
    }
    auto header = c.memory<int8_t>(part, kPartHeaderBytes);
    if (header[kPartLeftChild] >= 0 && header[0] != kPartLeafKind) {
        textures(c, base, static_cast<uint32_t>(header[kPartLeftChild]), offset);
    }
    if (header[kPartRightChild] >= 0) {
        textures(c, base, static_cast<uint32_t>(header[kPartRightChild]), offset);
    }
}
/** Offsets the textures of a model and stores its texture list. */
void setTextureList(Call &c, uint32_t model, uint32_t list, uint32_t offset) {
    textures(c, model - c.word(model) * kPartBytes, 0, offset);
    *c.memory<uint32_t>(model + kModelListOffset) = list;
}

/** Returns the height of one floor under a position, or nothing when the floor does not apply. */
std::optional<float> floorHeightUnder(const Call &c, uint32_t floor, uint32_t mask,
                                      const float *pos) {
    const auto allowed = *c.memory<uint16_t>(floor + kFloorMaskOffset);
    if (allowed && !(allowed & mask)) {
        return std::nullopt;
    }
    const bool flat = c.word(floor + kFloorMaskOffset) & kFloorFlatFlag;
    const auto n = c.word(floor);
    auto verts = c.memory<float[kVec3Count]>(floor + kFloorVertexOffset, n);
    const bool above = n && flat && !(verts[0][1] < pos[1]);
    if (!n || above || !dfs_insideFloor(verts, n, pos)) {
        return std::nullopt;
    }
    if (!flat && n < kVec3Count) {
        verts = c.memory<float[kVec3Count]>(floor + kFloorVertexOffset, kVec3Count);
    }
    return flat ? verts[0][1] : move_floor_height(verts[0], verts[1], verts[2], pos[0], pos[2]);
}
} // namespace

/** Renumbers the rooms, portals and volumes of a tile by its base index. */
void Call::bgTileSetRoomNums() {
    auto tile = arg(0), base = word(tile + kTileBaseOffset);
    const uint32_t portals = word(tile + kTilePortalCountOffset),
                   volumes = word(tile + kTileVolumeCountOffset),
                   rooms = word(tile + kTileRoomCountOffset);
    for (uint32_t i = 1; i <= portals; ++i) {
        auto pair = memory<uint32_t>(word(word(tile + kWordBytes) + kWordBytes * i), 2);
        for (int j = 0; j < 2; ++j) {
            if (int32_t(pair[j]) >= 0) {
                pair[j] += base;
            }
        }
    }
    for (uint32_t i = 0; i < volumes; ++i) {
        *memory<uint32_t>(word(tile + kTileVolumesOffset) + kVolumeBytes * i + kWordBytes) += base;
    }
    for (uint32_t i = 0; i < rooms; ++i) {
        auto model = word(word(tile) + (i + 1) * kWorldRoomBytes);
        *memory<uint32_t>(globals.proptable + (kFirstRoomProp + base + i) * kPropEntryBytes +
                          kWordBytes) = model;
        *memory<uint16_t>(globals.roomseals + (base + i) * 2) =
            *memory<uint16_t>(tile + kTileSealOffset);
    }
}
/** Offsets the textures of every room of a tile and its glass entries. */
void Call::bgTileSetTextureNums() {
    auto tile = arg(0), offset = word(tile + kTileTextureBaseOffset);
    const uint32_t n = word(tile + kTileRoomCountOffset);
    for (uint32_t i = 1; i <= n; ++i) {
        auto room = memory<WorldRoom>(word(tile) + i * kWorldRoomBytes);
        setTextureList(*this, room->resources[0], word(globals.leveltextures), offset);
        if (room->resources[kGlassResource]) {
            for (auto p = room->resources[kGlassResource];; p += kWordBytes) {
                const auto glass = word(p);
                if (!glass) {
                    break;
                }
                *memory<uint32_t>(glass + kWordBytes) += offset;
            }
        }
    }
}

/** Returns the level of a room as the current player sees it. */
void Call::bgRoomGetLevel() {
    result(views(word(word(globals.currentplayer)), arg(0), 1)->level);
}
/** Returns the floor list of a room. */
void Call::bgGetFloors() {
    result(resource(*this, 2));
}
/** Returns the wall list of a room. */
void Call::bgGetWalls() {
    result(resource(*this, kWallsResource));
}
/** Returns the glass list of a room. */
void Call::bgGetGlass() {
    result(resource(*this, kGlassResource));
}
/** Lists the rooms whose bounds overlap a box. */
void Call::bgRoomBBIntersection() {
    result(intersections(*this, RoomBox));
}
/** Lists the rooms whose floor bounds overlap a box. */
void Call::bgFloorBBIntersection() {
    result(intersections(*this, FloorBox));
}
/** Lists the rooms whose floor bounds overlap a box on the horizontal plane. */
void Call::bgFloorBBIntersectionXZ() {
    result(intersections(*this, FloorXZ));
}
/** Lists the rooms whose wall bounds overlap a box. */
void Call::bgWallBBIntersection() {
    result(intersections(*this, WallBox));
}
/** Finds the level volume with a given id. */
void Call::bgGetVolume() {
    const uint32_t n = word(globals.bgNumVolumes);
    auto p = word(globals.levelvolumes);
    for (uint32_t i = 0; i < n; ++i, p += kVolumeBytes) {
        if (word(p) == arg(0)) {
            return result(p);
        }
    }
    result(0);
}

/** Lists the rooms behind the portals whose bounds overlap a box. */
void Call::bgPortalBBIntersection() {
    const uint32_t n = word(globals.bgNumPortals), limit = arg(2);
    uint32_t count = 0;
    auto query = memory<SceneBounds>(arg(0));
    for (uint32_t i = 1; i <= n && count < limit; ++i) {
        if (!dfs_intersects(memory<SceneBounds>(word(globals.portaldata) + i * kPortalBoxBytes),
                            query, RoomBox)) {
            continue;
        }
        auto pair = memory<uint32_t>(word(word(globals.levelportals) + i * kWordBytes), 2);
        const uint32_t previous = count;
        for (int k = 0; k < 2 && count < limit; ++k) {
            uint32_t j = 0;
            while (j < previous && word(arg(1) + kWordBytes * j) != pair[k]) {
                ++j;
            }
            if (j == previous) {
                *memory<uint32_t>(arg(1) + kWordBytes * count++) = pair[k];
            }
        }
    }
    result(count);
}
/** Lists the rooms next to a room without duplicates. */
void Call::bgGetNeighbours() {
    auto list = resource(*this, 1);
    const uint32_t n = word(list), limit = arg(2);
    uint32_t count = 0;
    for (uint32_t i = 0; i < n && i < limit; ++i) {
        auto portal = word(word(globals.levelportals) +
                           word(list + kWordBytes + kWordBytes * i) * kWordBytes);
        auto other = word(portal) == arg(0) ? word(portal + kWordBytes) : word(portal);
        uint32_t j = 0;
        while (j < count && word(arg(1) + j * kWordBytes) != other) {
            ++j;
        }
        if (j == count) {
            *memory<uint32_t>(arg(1) + count++ * kWordBytes) = other;
        }
    }
    result(count);
}

/** Finds the highest floor under a position and reports which floor it is. */
void Call::moveFindFloorHeight() {
    float best = *memory<float>(globals.lastfloorheight - kWordBytes);
    uint32_t selected = 0;
    auto pos = point(2);
    for (auto p = arg(0);; p += kWordBytes) {
        const auto floor = word(p);
        if (!floor) {
            break;
        }
        const auto y = floorHeightUnder(*this, floor, arg(1), pos);
        if (y && best < *y && *y < pos[1]) {
            selected = floor;
            best = *y;
        }
    }
    if (arg(kArg3)) {
        *memory<uint32_t>(arg(kArg3)) = selected;
    }
    ctx->f[0] = best;
}

/** Loads one matrix of the animation array into the modelview stack. */
void Call::anim_LoadMatrix() {
    modelview(*this, word(globals.animMTXarray) + kMatrixBytes * arg(0), 2);
}
/** Sets the animation matrix array. */
void Call::anim_SetMatrixArray() {
    *memory<uint32_t>(globals.animMTXarray) = arg(0);
}
/** Applies a modelview stack operation to a matrix. */
void Call::anim_SetModelview() {
    modelview(*this, arg(0), arg(1));
}
/** Pops one matrix off the modelview stack. */
void Call::anim_PopModelview() {
    --*memory<uint32_t>(globals.animMTX_stackpos);
    *memory<uint32_t>(globals.animMTX_offset) = 0;
}
/** Returns the guest address of the current modelview matrix. */
void Call::anim_GetModelview() {
    result(globals.animMTX +
           kMatrixBytes * (word(globals.animMTX_stackpos) + word(globals.animMTX_offset)));
}
/** Tells whether a character plays the animation in either slot. */
void Call::curAnim() {
    result(matches(*this, 0));
}
/** Tells whether a character plays the animation in the first slot. */
void Call::curAnimSlot1() {
    result(matches(*this, 1));
}
/** Tells whether a character plays the animation in the second slot. */
void Call::curAnimSlot2() {
    result(matches(*this, 2));
}
/** Returns the completion of the animation of a character. */
void Call::curAnimComplete() {
    result(word(arg(0) + (word(arg(0) + kAnimSlot2Offset) ? kAnimSlot2CompleteOffset
                                                          : kAnimSlot1CompleteOffset)));
}
/** Sets the playback speed of the animation of a character. */
void Call::curAnimSpeed() {
    *memory<float>(arg(0) + kAnimSpeedOffset) = ctx->f[kFpArg0];
}

/** Relocates the parts of an object by an offset. */
void Call::obRelocate() {
    const auto n = static_cast<int32_t>(word(arg(0)));
    if (n > 0) {
        const auto count = static_cast<uint32_t>(n);
        dfs_relocateParts(
            memory<uint32_t[kPartWordCount]>(arg(0) - count * kPartBytesUnsigned, count), n,
            arg(1));
    }
}
/** Offsets the textures of one part of an object. */
void Call::partSetTextureOffset() {
    textures(*this, arg(0) - word(arg(0)) * kPartBytes, arg(1), arg(2));
}
/** Sets the texture list of an object with a texture offset. */
void Call::obSetTexList() {
    // The caller supplies the offset in a2, which survives the call with index zero.
    setTextureList(*this, arg(0), arg(1), arg(2));
}
/** Resets the override fields of an object instance. */
void Call::obInstResetOverride() {
    auto fields = memory<uint32_t>(arg(0) + kOverrideStatesOffset, kOverrideFieldCount);
    fields[0] = globals.overrideStart;
    fields[1] = fields[2] = UINT32_MAX;
    std::memset(fields + kOverrideClearedFirst, 0, kOverrideClearedCount * sizeof(uint32_t));
}

/** Returns the guest address of the challenge definition with a given number. */
void Call::challengeGetSetupNum() {
    result(globals.challengedefs + kChallengeDefBytes * arg(0));
}
/** Returns the current challenge definition. */
void Call::challengeGetSetup() {
    result(challenge());
}
/** Returns the score of the current challenge. */
void Call::challengeGetScore() {
    result(word(globals.challengescore));
}
/** Finds the score condition of a challenge, or zero when it has none. */
uint32_t Call::scoreCondition(uint32_t index) const {
    auto def = globals.challengedefs + kChallengeDefBytes * index;
    const uint32_t n = word(def + kChallengeConditionCountOffset);
    auto p = word(def + kChallengeConditionsOffset);
    for (uint32_t i = 0; i < n; ++i, p += kChallengeConditionBytes) {
        if (word(p) & kConditionScoreFlag) {
            return p;
        }
    }
    return 0;
}
/** Returns the score condition of a challenge. */
void Call::challengeGetScoreCondition() {
    result(scoreCondition(arg(0)));
}
/** Returns the frames left before the time condition of the challenge ends. */
void Call::GetChallengeTimeLeft() {
    auto def = challenge();
    const uint32_t n = word(def + kChallengeConditionCountOffset);
    auto p = word(def + kChallengeConditionsOffset);
    for (uint32_t i = 0; i < n; ++i, p += kChallengeConditionBytes) {
        if (!word(p + kWordBytes)) {
            return result(word(p + kConditionTimeOffset) - word(globals.gameframe));
        }
    }
    result(0);
}
/** Recomputes the allowed cheats from the unlocked set and the game mode. */
void Call::cheatsReset() {
    *memory<uint32_t>(globals.allowedcheats) =
        param(kParamFlagsIndex) & kCheatsBlockedFlags
            ? 0
            : dfs_allowedCheats(
                  memory<uint32_t[kCheatDefWordCount]>(globals.cheatdefs, kCheatDefCount),
                  word(globals.unlockedcheats), param(kParamModeIndex));
}
