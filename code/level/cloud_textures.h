// SPDX-License-Identifier: GPL-3.0-or-later
// The two cloud textures of the front end wallpaper, read from the player's disc. They never leave
// the player's machine.
#pragma once
#include "sys/sys_clouds.h"
#include "texture_reader.h"

namespace df::level {

/**
 * Decodes clouds.qpm and back1.qpm, in that order, with their alpha in the units of the console and
 * their edge steps taken out. Throws std::runtime_error when one is missing or does not decode to
 * sides that are powers of two.
 */
dfs::sys::CloudPair read_clouds(const TextureReader &read);

} // namespace df::level
