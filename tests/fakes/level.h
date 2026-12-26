// SPDX-License-Identifier: GPL-3.0-or-later
// A made up level for the ragdoll tests: one room with floors and walls, laid into guest memory the
// way the game keeps them, so this proves the machinery and not the offsets.
#pragma once
#include "ee/guest.h"
#include "g_promote.h"
#include "g_public.h"
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <vector>

namespace dfs::test::level {
/** Where the room records, the two lists and the floor and wall records lie, past every person. */
constexpr uint32_t kRooms = 0x900000, kFloorList = 0x901000, kWallList = 0x902000;
constexpr uint32_t kRecords = 0x910000, kRecordBytes = 0x100, kRoomBytes = 44;

/** A floor polygon by its corners. */
struct Floor {
    std::vector<std::array<float, 3>> corners;
};
/** A wall from one point to another on the ground plane, between two heights. The game stops a
 * mover on the side (end z minus start z, 0, start x minus end x) points to. */
struct Wall {
    float x1, z1, x2, z2, foot, top;
};

/** Writes bytes into guest memory. */
template <class T> void poke(uint32_t at, const T &value) {
    std::memcpy(g_ram + at, &value, sizeof value);
}

/** Lays one room with these floors and walls and makes it the level of the guest. */
inline void lay(const std::vector<Floor> &floors, const std::vector<Wall> &walls = {}) {
    assert(game_promote_select("us-2.0"));
    const GameRoomTable table = game_room_table();
    poke(table.rooms, kRooms);
    poke(table.count, int32_t{1});
    const std::array<uint32_t, 5> resources = {0, 0, kFloorList, kWallList, 0};
    poke(kRooms + kRoomBytes, resources);
    uint32_t record = kRecords;
    for (size_t i = 0; i < floors.size(); ++i, record += kRecordBytes) {
        poke(kFloorList + static_cast<uint32_t>(i) * 4, record);
        poke(record, static_cast<uint32_t>(floors[i].corners.size()));
        poke(record + 4, uint32_t{0}); // every layer, no flag
        for (size_t k = 0; k < floors[i].corners.size(); ++k) {
            poke(record + 8 + static_cast<uint32_t>(k) * 12, floors[i].corners[k]);
        }
    }
    poke(kFloorList + static_cast<uint32_t>(floors.size()) * 4, uint32_t{0});
    for (size_t i = 0; i < walls.size(); ++i, record += kRecordBytes) {
        const Wall &w = walls[i];
        poke(kWallList + static_cast<uint32_t>(i) * 4, record);
        poke(record, uint32_t{0});
        poke(record + 4,
             std::array<float, 8>{w.x1, w.foot, w.z1, w.top, w.x2, w.foot, w.z2, w.top});
    }
    poke(kWallList + static_cast<uint32_t>(walls.size()) * 4, uint32_t{0});
}

/** A level floor at a height over a span of the ground plane. */
inline Floor flat(float x0, float x1, float z0, float z1, float y) {
    return {{{x0, y, z0}, {x1, y, z0}, {x1, y, z1}, {x0, y, z1}}};
}
} // namespace dfs::test::level
