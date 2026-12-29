// SPDX-License-Identifier: GPL-3.0-or-later
// The models and levels of the disc as glb files, and back.
//
// Each part of a model is one node with its name, and its places count in the units of the disc,
// where y points up. A room is a node that holds its parts, floors, walls and glass panes. Every
// corner carries its number as _INDEX, by which it is known again after an editor sorted them.
//
// A mesh whose triangles are the same goes back to where it was. One with other triangles gets new
// strips in the space that the old ones leave, so a file never grows. Floors, walls, glass panes
// and portals keep their triangles, and only their corners may move.
#pragma once
#include "shapes.h"
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace df::level {

/** Reads the meshes of one kind of file. */
using ShapeReader = Shapes (*)(std::span<const uint8_t> file);

/** The glb file of a disc file. */
std::vector<uint8_t> open_shapes(std::span<const uint8_t> disc, std::string_view kind,
                                 ShapeReader reader);
/** The disc file of a glb file. Throws std::runtime_error, with what to do about it, when an edit
 *  does not fit the game. */
std::vector<uint8_t> close_shapes(std::span<const uint8_t> open, std::string_view kind,
                                  ShapeReader reader);

} // namespace df::level
