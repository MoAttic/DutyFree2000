// SPDX-License-Identifier: GPL-3.0-or-later
// Draws parts of a disc file with other triangles than before.
#pragma once
#include "shapes.h"
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace df::level {

/** A triangle and its entry of the texture list. */
using Textured = std::pair<int32_t, ObTriangle>;

/** The new look of a mesh that has strips. */
struct Redrawn {
    const Mesh *mesh = nullptr;
    /** The words of every vertex, stream by stream in the order of the mesh. */
    std::vector<std::vector<uint32_t>> words;
    std::vector<Textured> triangles;
};

/**
 * Writes the new strips, vertices and chunks of parts. They take the bytes that only the old ones
 * of these parts used, so the file keeps its size. shapes are the meshes of the file, and shown the
 * other bytes that the glb file shows. Throws std::runtime_error when the new ones need more room.
 */
void redraw(std::vector<uint8_t> &file, const Shapes &shapes, std::span<const Range> shown,
            const std::vector<Redrawn> &parts);

} // namespace df::level
