// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_prop_native.h"
extern "C" {
#include "g_environment.h"
}
#include "g_public.h"
#include "g_rooms.h"

namespace {
/** Record offsets, sizes and limits of prop/prop.c. */
constexpr int kCorpseFlagsOffset = 16;
constexpr int kDoorActivateOffset = 28;
constexpr int kDoorBodyOffset = 352;
constexpr int kDoorLockedOffset = 20;
constexpr int kDoorOpenOffset = 24;
constexpr int kPropEntryBytes = 28;
constexpr int kPropFlagCanNotPush = 16;
constexpr int kPropFlagCanPush = 8;
constexpr int kPropFlagsOffset = 24;
constexpr int kFloorsColumnOffset = 8;
constexpr int kPropHandlerBytes = 12;
constexpr int kPropHandlerSlotOffset = 8;
constexpr int kPropHandlerTableOffset = 360;
constexpr int kPropNameOffset = 8;
constexpr int kPropObOffset = 4;
constexpr int kPropWallsFloorsMask = 6;
constexpr int kWallsFloorsRowBytes = 16;

/** Reads the flag word of a prop table entry. */
uint32_t propFlags(GuestCall &c) {
    return c.word(c.globals.proptable + kPropEntryBytes * c.arg(0) + kPropFlagsOffset);
}

/** Returns the door body address of the door the call names. */
uint32_t door(GuestCall &c) {
    return c.word(c.word(c.globals.doors + kWordBytes * c.arg(0)) + kDoorBodyOffset);
}

/** Copies the original walls or floors geometry and parts words to the output pointers. */
void original(GuestCall &c, bool floors) {
    auto row = c.globals.PropWallsFloors + kWallsFloorsRowBytes * c.arg(0) +
               (floors ? kFloorsColumnOffset : 0);
    auto geometry = c.word(row), parts = c.word(row + kWordBytes);
    // Floors and walls have opposite store order for aliased output pointers.
    const auto first = floors ? parts : geometry;
    const auto second = floors ? geometry : parts;
    *c.memory<uint32_t>(c.arg(floors ? 2 : 1)) = first;
    *c.memory<uint32_t>(c.arg(floors ? 1 : 2)) = second;
}
} // namespace

/** Returns the bounds recalculation bit of a prop. */
void PropUnit::propNeedsBoundsCalculating() {
    result(propFlags(*this) & 1);
}

/** Returns the bit that stops a prop from pushing others. */
void PropUnit::propDoCollisionsCanNotPush() {
    result(propFlags(*this) & kPropFlagCanNotPush);
}

/** Returns the bit that lets a prop push others. */
void PropUnit::propDoCollisionsCanPush() {
    result(propFlags(*this) & kPropFlagCanPush);
}

/** Returns the draw flags of the props for the local player count. */
void PropUnit::getPropViewportDrawFlags() {
    result(dfs_viewportFlags(word(globals.local_count)));
}

/** Sets the activation bit of a door. */
void PropUnit::doorActivate() {
    slot(arg(0) + kDoorActivateOffset) |= 1;
}

/** Locks a door. */
void PropUnit::doorLock() {
    slot(door(*this) + kDoorLockedOffset) = 1;
}

/** Unlocks a door. */
void PropUnit::doorUnlock() {
    slot(door(*this) + kDoorLockedOffset) = 0;
}

/** Marks a door as opening. */
void PropUnit::doorOpen() {
    slot(door(*this) + kDoorOpenOffset) = 1;
}

/** Marks a door as closing. */
void PropUnit::doorClose() {
    slot(door(*this) + kDoorOpenOffset) = 0;
}

/** Updates the flags of a corpse prop for one frame. */
void PropUnit::corpsePropTick() {
    auto &flags = slot(arg(0) + kCorpseFlagsOffset);
    flags = dfs_corpseFlags(flags);
}

/** Returns whether the control panel prop is activated. */
void PropUnit::propControlPanelActivated() {
    result(word(globals.controlPanelActivated));
}

/** Returns the original walls geometry of a prop. */
void PropUnit::propGetOriginalWalls() {
    original(*this, false);
}

/** Returns the original floors geometry of a prop. */
void PropUnit::propGetOriginalFloors() {
    original(*this, true);
}

/** Returns the name word of a prop table entry. */
void PropUnit::propGetName() {
    result(word(globals.proptable + kPropEntryBytes * arg(0) + kPropNameOffset));
}

/** Stores the object word of a prop table entry. */
void PropUnit::propSetOb() {
    *memory<uint32_t>(globals.proptable + kPropEntryBytes * arg(0) + kPropObOffset) = arg(1);
}

/** Stores a handler and its argument into a prop handler slot. */
void PropUnit::propSetHandler() {
    auto handler = arg(0) + kPropHandlerTableOffset + kPropHandlerBytes * arg(1);
    *memory<uint32_t>(handler + kPropHandlerSlotOffset) = arg(kArg3);
    *memory<uint32_t>(handler) = arg(2);
}

/** Returns the type word of a prop table entry. */
void PropUnit::getPropType() {
    result(word(globals.proptable + kPropEntryBytes * arg(0)));
}

/** Returns the walls and floors recalculation bits of a prop. */
void PropUnit::propNeedsWallsFloorsCalculating() {
    result(word(globals.proptable + kPropEntryBytes * arg(0) + kPropFlagsOffset) &
           kPropWallsFloorsMask);
}

/** Asks once for each tick who draws the rooms, before the guest builds its draw lists. */
void PropUnit::propGfxRoomPreproc() {
    rooms_begin_tick();
    runBody();
}

/** Draws one pass of a room with the props that stand in it. */
void PropUnit::propGfxRoom() {
    rooms_draw(*this);
}

GameCorpseTable game_corpse_table() {
    const GuestSymbols *at = game_symbols();
    if (!at) {
        return {};
    }
    // The first US release marks no override with 0, the later editions with -1.
    const uint32_t unfaded = at->earlyUS ? 0 : UINT32_MAX;
    return {at->spawngroups, at->corpseDataUsed, unfaded};
}
