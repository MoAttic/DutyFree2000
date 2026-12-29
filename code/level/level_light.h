// SPDX-License-Identifier: GPL-3.0-or-later
// The light of Baked and Dynamic on a disc level. A lamp record of the disc holds a colour and no
// brightness, no record holds a sun, and the light that Authentic draws is in the vertex colours.
// So all three parts of the light are fitted to them. First comes the sun, for a level with an open
// sky: of all directions, the one whose facing and traced shadows explain most of the colours
// outdoors. Then comes the brightness of each lamp. What neither explains is the ambient light of
// its room, which is thus the light in the shadow of the sun. The sun is the last light of the
// light scene. The ambient light is kept in levels/levelN.ambient.bin, little endian: the magic
// "DFAM", the version 1, the count of rooms, then for each room in rising order its number and its
// red, green and blue as floats, 1.0 showing a texture as it is.
#pragma once
#include "level_scene.h"
#include <cstdint>
#include <span>
#include <vector>

namespace df::level {

/** Sets the intensity of every lamp of the scene and the ambient light of every room that has a
 *  surface, and adds the sun of a level whose vertex colours show one. */
void derive_light(Scene &scene);

/** The bytes of an ambient file of these rooms. */
std::vector<uint8_t> encode_ambient(std::span<const RoomAmbient> rooms);

/** The rooms of an ambient file. Throws std::runtime_error when the bytes are no such file. */
std::vector<RoomAmbient> read_ambient(std::span<const uint8_t> file);

} // namespace df::level
