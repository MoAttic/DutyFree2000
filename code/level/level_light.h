// SPDX-License-Identifier: GPL-3.0-or-later
// The light of Baked and Dynamic on a disc level. A lamp record of the disc holds a colour and no
// brightness, no record holds a sun, and the light that Authentic draws is in the vertex colours.
// So the lights are fitted to them. First comes the sun, for a level with an open sky: of all
// directions, the one whose facing and traced shadows explain most of the colours outdoors. Then
// comes the brightness of each lamp. The sun is the last light of the light scene.
//
// The vertex colours themselves go along as the painted light, in levels/levelN.painted_light.bin.
// The renderer fits what a mode lights to them corner by corner, so that the dark places its
// artists painted stay dark. The file is little endian: the magic "DFPL", the version 1, the count
// of vertices, then the red, green and blue byte of every vertex in the order of the light scene,
// 128 showing a texture as it is.
#pragma once
#include "level_scene.h"
#include <cstdint>
#include <span>
#include <vector>

namespace df::level {

/** Sets the intensity of every lamp of the scene and adds the sun of a level whose vertex colours
 *  show one. */
void derive_light(Scene &scene);

/** The bytes of a painted light file of these vertex colours, 1.0 showing a texture as it is. */
std::vector<uint8_t> encode_painted_light(std::span<const MoTechVec3> colors);

/** The vertex colours of a painted light file. Throws std::runtime_error when the bytes are no such
 *  file. */
std::vector<MoTechVec3> read_painted_light(std::span<const uint8_t> file);

} // namespace df::level
