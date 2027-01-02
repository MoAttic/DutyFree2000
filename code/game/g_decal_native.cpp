// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_decal_native.h"
extern "C" {
#include "g_world.h"
}
#include "g_cheats_native.h"

namespace {
/** Record offsets, sizes and limits of fx/decal.c. */
constexpr int kCheatDecalMask = 16;
constexpr int kPropKindMoving = 256;
constexpr int kPropKindOffset = 8;
constexpr int kPropRoomOffset = 12;
} // namespace

/** Returns the room a decal on a prop belongs to. */
void DecalUnit::decalGetRoomFromProp() {
    result(word(arg(0) + kPropKindOffset) == kPropKindMoving ? word(globals.s_MovingPropRoom)
                                                             : word(arg(0) + kPropRoomOffset));
}

/** Chooses the texture, scale and colour of a bullet decal. */
void DecalUnit::decalGetBulletTexScaleCol() {
    const DecalOutput out = {memory<uint32_t>(arg(1)), memory<float>(arg(2)),
                             memory<uint32_t>(arg(kArg3))};
    const DecalRandom rng = {memory<uint64_t>(globals.seed), memory<uint32_t>(globals.count)};
    dfs_decalStyle(arg(0), static_cast<int>(cheats_in_use(*this) & kCheatDecalMask), &out, &rng);
}
