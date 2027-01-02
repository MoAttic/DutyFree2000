// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_bg_native.h"
#include "g_ob_native.h"
#include "g_public.h"
#include "g_rooms.h"

namespace {
/** Record offsets, sizes and limits of bg/bg.c. */
constexpr uint32_t kWorldRoomBytes = sizeof(WorldRoom);
constexpr uint32_t kRoomViewBytes = sizeof(RoomView);
constexpr int kTilePortalBaseOffset = 36;
constexpr int kTileRoomCountOffset = 16;
constexpr int kPortalFlagsOffset = 22;
constexpr int kFirstRoomProp = 513;
constexpr int kGlassResource = 4;
constexpr int kPropEntryBytes = 28;
constexpr int kTileBaseOffset = 32;
constexpr int kTilePortalCountOffset = 20;
constexpr int kTileSealOffset = 52;
constexpr int kTileTextureBaseOffset = 40;
constexpr int kTileVolumeCountOffset = 28;
constexpr int kTileVolumesOffset = 12;
constexpr int kVolumeBytes = 44;
constexpr int kWallsResource = 3;

/** Returns a reference to the flag half word of a level portal. */
uint16_t &portalFlags(GuestCall &c) {
    auto portals = c.word(c.globals.levelportals);
    return *c.memory<uint16_t>(c.word(portals + kWordBytes * c.arg(0)) + kPortalFlagsOffset);
}

/** Reads one resource pointer of the level room the call names. */
uint32_t resource(const GuestCall &c, unsigned field) {
    return c.memory<WorldRoom>(c.word(c.globals.levelrooms) + c.arg(0) * kWorldRoomBytes)
        ->resources[field];
}
} // namespace

/** Offsets the portal numbers of a tile by the tile base. */
void BgUnit::bgTileSetPortalNums() {
    const uint32_t n = word(arg(0) + kTileRoomCountOffset);
    for (uint32_t i = 1; i <= n; i++) {
        auto p = word(word(arg(0)) + i * kWorldRoomBytes + kWordBytes);
        const int32_t signedCount = sword(p);
        if (signedCount <= 0) {
            continue;
        }
        const auto count = static_cast<uint32_t>(signedCount);
        auto list = memory<uint32_t>(p + kWordBytes, count);
        for (uint32_t j = 0; j < count; j++) {
            list[j] += word(arg(0) + kTilePortalBaseOffset);
        }
    }
}

/** Sets the disabled bit of a level portal. */
void BgUnit::bgPortalDisable() {
    portalFlags(*this) |= 1;
}

/** Clears the disabled bit of a level portal. */
void BgUnit::bgPortalEnable() {
    portalFlags(*this) &= static_cast<uint16_t>(~1u);
}

/** Renumbers the rooms, portals and volumes of a tile by its base index. */
void BgUnit::bgTileSetRoomNums() {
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
void BgUnit::bgTileSetTextureNums() {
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
void BgUnit::bgRoomGetLevel() {
    result(room_views(*this, word(word(globals.currentplayer)), arg(0), 1)->level);
}

/** Returns the floor list of a room. */
void BgUnit::bgGetFloors() {
    result(resource(*this, 2));
}

/** Returns the wall list of a room. */
void BgUnit::bgGetWalls() {
    result(resource(*this, kWallsResource));
}

/** Returns the glass list of a room. */
void BgUnit::bgGetGlass() {
    result(resource(*this, kGlassResource));
}

/** Finds the level volume with a given id. */
void BgUnit::bgGetVolume() {
    const uint32_t n = word(globals.bgNumVolumes);
    auto p = word(globals.levelvolumes);
    for (uint32_t i = 0; i < n; ++i, p += kVolumeBytes) {
        if (word(p) == arg(0)) {
            return result(p);
        }
    }
    result(0);
}

/** Lists the rooms next to a room without duplicates. */
void BgUnit::bgGetNeighbours() {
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

/** Tells whether a room is visible to the current player. */
void BgUnit::isroomvisible() {
    result(dfs_visible(room_views(*this, word(word(globals.currentplayer)), arg(0), 1)));
}

/** Tells whether any local player can see a room. */
void BgUnit::isRoomVisibleByAnyPlayer() {
    const uint32_t players = word(globals.local_count);
    for (uint32_t i = 0; i < players; i++) {
        if (dfs_visible(room_views(*this, i, arg(0), 1))) {
            return result(1);
        }
    }
    result(0);
}

/** Marks which rooms a player sees and tells whether any is visible. */
void BgUnit::bgIsAnyRoomsVisibleByPlayer() {
    const int32_t n = sword(globals.bgNumRooms);
    const auto count = static_cast<uint32_t>(n);
    result(n > 0 &&
           dfs_anyVisible(room_views(*this, arg(1), 1, count), memory<int32_t>(arg(0), count), n));
}

/** The room views of one player, starting at a room. */
RoomView *room_views(const GuestCall &call, uint32_t player, uint32_t room, uint32_t n) {
    return call.memory<RoomView>(
        call.word(call.globals.roomdata + player * kWordBytes) + room * kRoomViewBytes, n);
}

/** Tells the host what this view shows, then lets the guest draw what it still draws. The world
 *  begins here and goes on through the effects that lvGfx draws after it. */
void BgUnit::bgGfx() {
    rooms_begin_view(*this);
    runBody();
    rooms_end_view();
}

GameRoomTable game_room_table() {
    const GuestSymbols *at = game_symbols();
    return at ? GameRoomTable{at->levelrooms, at->bgNumRooms} : GameRoomTable{};
}
