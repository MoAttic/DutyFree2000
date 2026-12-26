// SPDX-License-Identifier: GPL-3.0-or-later
#include "boot/game_level.h"
#include "boot/game_figure.h"
#include "g_public.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

extern "C" {
#include "g_world.h"
}

namespace dfs::level {
namespace {
using figure::peek;

/** The room lists that hold the floors and the walls, among the resources of a room. */
constexpr int kFloorList = 2, kWallList = 3;
/** From a floor: its flags, its corners and the flag of a level floor, which lies at the height of
 *  its first corner. */
constexpr uint32_t kFloorFlags = 6, kFloorCorners = 8;
constexpr uint16_t kFlatFloor = 0x10;
/** From a wall: its two ends, each a point at the foot and the height of its top. */
constexpr uint32_t kWallEnds = 4;
constexpr size_t kWallFloats = 8;
/** Far past any level, so broken memory ends a walk instead of running it on. */
constexpr int32_t kMostRooms = 1024;
constexpr uint32_t kMostListed = 4096, kMostCorners = 64;
/** A triangle whose doubled area squared is no larger has no face. */
constexpr float kFlattest = 1.0e-10f;

/** Tells whether the engine can hold a corner. False for no number. */
bool holds(const MoTechVec3 &p) {
    return std::fabs(p.x) <= kCornerMost && std::fabs(p.y) <= kCornerMost &&
           std::fabs(p.z) <= kCornerMost;
}

/** Adds a triangle unless it has no face. */
void add(Mesh &mesh, const MoTechVec3 &a, const MoTechVec3 &b, const MoTechVec3 &c,
         uint16_t surface) {
    const MoTechVec3 face = motech_vec3_cross(motech_vec3_sub(b, a), motech_vec3_sub(c, a));
    if (!(motech_vec3_dot(face, face) > kFlattest)) {
        return;
    }
    const auto first = static_cast<uint32_t>(mesh.vertices.size());
    mesh.vertices.insert(mesh.vertices.end(), {a, b, c});
    mesh.indices.insert(mesh.indices.end(), {first, first + 1, first + 2});
    mesh.surfaces.push_back(surface);
}

/** Adds a floor polygon, facing up. False when its record is broken. */
bool add_floor(Mesh &mesh, uint32_t floor) {
    const auto count = peek<uint32_t>(floor);
    const auto flags = peek<uint16_t>(floor + kFloorFlags);
    if (!count || !flags || *count > kMostCorners) {
        return false;
    }
    std::array<MoTechVec3, kMostCorners> corners{};
    for (uint32_t i = 0; i < *count; ++i) {
        const auto corner =
            peek<MoTechVec3>(floor + kFloorCorners + i * static_cast<uint32_t>(sizeof(MoTechVec3)));
        if (!corner || !holds(*corner)) {
            return false;
        }
        corners[i] = *corner;
        if ((*flags & kFlatFloor) != 0) {
            corners[i].y = corners[0].y;
        }
    }
    // Twice the signed area seen from above tells which way round the corners go.
    float up = 0;
    for (uint32_t i = 0; i < *count; ++i) {
        const MoTechVec3 &a = corners[i], &b = corners[(i + 1) % *count];
        up += (a.z - b.z) * (a.x + b.x);
    }
    if (up < 0) {
        std::reverse(corners.begin(), corners.begin() + *count);
    }
    for (uint32_t i = 2; i < *count; ++i) {
        add(mesh, corners[0], corners[i - 1], corners[i], kFloorSurface);
    }
    return true;
}

/** Adds a wall as two triangles that face the side the game stops a mover on, which is the side
 *  (end z minus start z, 0, start x minus end x) points to. False when its record is broken. */
bool add_wall(Mesh &mesh, uint32_t wall) {
    const auto ends = peek<std::array<float, kWallFloats>>(wall + kWallEnds);
    if (!ends) {
        return false;
    }
    const auto &[x1, y1, z1, top1, x2, y2, z2, top2] = *ends;
    const MoTechVec3 foot1{x1, y1, z1}, head1{x1, top1, z1}, foot2{x2, y2, z2}, head2{x2, top2, z2};
    const bool first_edge = holds(foot1) && holds(head1);
    if (!first_edge || !holds(foot2) || !holds(head2)) {
        return false;
    }
    add(mesh, foot1, head1, foot2, kWallSurface);
    add(mesh, foot2, head1, head2, kWallSurface);
    return true;
}

/** Adds every record of a null terminated list of a room. False when the list or one of its records
 *  is broken. */
bool add_list(Mesh &mesh, uint32_t list, bool (*record)(Mesh &, uint32_t)) {
    if (list == 0) {
        return true;
    }
    for (uint32_t i = 0; i < kMostListed; ++i) {
        const auto item = peek<uint32_t>(list + i * static_cast<uint32_t>(sizeof(uint32_t)));
        if (!item) {
            return false;
        }
        if (*item == 0) {
            return true;
        }
        if (!record(mesh, *item)) {
            return false;
        }
    }
    return false;
}
} // namespace

bool same(const Mesh &a, const Mesh &b) {
    const bool same_shape = a.indices == b.indices && a.surfaces == b.surfaces &&
                            a.vertices.size() == b.vertices.size();
    return same_shape && std::memcmp(a.vertices.data(), b.vertices.data(),
                                     a.vertices.size() * sizeof(MoTechVec3)) == 0;
}

std::optional<Mesh> read_mesh(std::string &why) {
    const GameRoomTable at = game_room_table();
    const auto count = peek<int32_t>(at.count);
    const auto table = peek<uint32_t>(at.rooms);
    const bool unread = !count || !table || *table == 0;
    if (unread || *count < 1 || *count > kMostRooms) {
        why = "no rooms stand in guest memory";
        return {};
    }
    Mesh mesh;
    // Rooms are numbered from 1.
    for (int32_t i = 1; i <= *count; ++i) {
        const auto room = peek<WorldRoom>(*table + static_cast<uint32_t>(i) *
                                                       static_cast<uint32_t>(sizeof(WorldRoom)));
        if (!room || !add_list(mesh, room->resources[kFloorList], add_floor) ||
            !add_list(mesh, room->resources[kWallList], add_wall)) {
            why = "room " + std::to_string(i) + " cannot be read";
            return {};
        }
    }
    if (mesh.surfaces.empty()) {
        why = "the rooms hold no floor or wall";
        return {};
    }
    return mesh;
}
} // namespace dfs::level
