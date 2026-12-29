// SPDX-License-Identifier: GPL-3.0-or-later
// Joins triangles into the strips that the game draws.
#pragma once
#include "ob_model.h"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace df::level {

/** A run of corners in which every three that follow one another are a triangle. */
struct Strip {
    std::vector<uint32_t> corners;
    bool flip = false; /**< The first triangle winds the other way. */
};

/**
 * Strips of at most this many corners, at least 3, that hold every triangle once with its winding.
 * A triangle that names a corner twice covers nothing and is left out.
 */
std::vector<Strip> strips_of(const std::vector<ObTriangle> &triangles, size_t most);

} // namespace df::level
