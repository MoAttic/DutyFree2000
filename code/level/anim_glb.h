// SPDX-License-Identifier: GPL-3.0-or-later
// The animations of the disc as glb files, and back. Each track is one node, named by its number,
// that moves and turns. The file of the disc does not say which bone hangs on which, so the nodes
// lie side by side and each moves in the space of its bone.
#pragma once
#include <cstdint>
#include <span>
#include <vector>

namespace df::level {

/** The glb file of an animation. Throws std::runtime_error when the bytes are none. */
std::vector<uint8_t> open_animation(std::span<const uint8_t> disc);
/**
 * The animation of a glb file. One with the same key times and no track that moves or turns where
 * it stood still before is written in place. Any other is laid out anew. most is the size of the
 * disc file. Throws std::runtime_error when the new one is larger.
 */
std::vector<uint8_t> close_animation(std::span<const uint8_t> open, size_t most);

} // namespace df::level
