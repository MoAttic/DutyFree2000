// SPDX-License-Identifier: GPL-3.0-or-later
// The level the guest stands on, as a triangle mesh the ragdolls collide with. It is read from the
// floors and walls of every room, the same records the movement of the game reads. Props keep their
// own lists, so doors and crates are not part of it. Only plain arithmetic is used, so every
// machine of a match gets the same mesh.
#pragma once
#include "sys/sys_motech.h"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

extern "C" {
#include <motech/physics.h>
}

namespace dfs::level {
/** The surface numbers of the triangles. */
inline constexpr uint16_t kFloorSurface = 1, kWallSurface = 2;
/** The farthest a corner may lie from the origin on one axis, for the engine to hold it. */
inline constexpr float kCornerMost = 1.0e6f;

/** The triangles of a level. Counter clockwise ones face the side the game collides on. */
struct Mesh {
    std::vector<MoTechVec3> vertices;
    std::vector<uint32_t> indices;
    std::vector<uint16_t> surfaces;
};

/** Tells whether two meshes hold the same triangles. */
bool same(const Mesh &a, const Mesh &b);

/** Reads the level out of guest memory. Empty when no level stands there or one of its records is
 *  broken, and why then says which. */
std::optional<Mesh> read_mesh(std::string &why);
} // namespace dfs::level
