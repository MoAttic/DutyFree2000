// SPDX-License-Identifier: GPL-3.0-or-later
// The two cloud textures of the front end wallpaper, read from the player's disc. They never leave
// the player's machine.
#pragma once
#include "p4ck.h"
#include "sys/sys_clouds.h"
#include <cstddef>

namespace df::level {

/** The pack of the disc that holds the textures of the front end. */
inline constexpr const char *kCloudPack = "PAK/MISC.PAK";

/**
 * Decodes clouds.qpm and back1.qpm, in that order, from a pack of this size, with their alpha in
 * the units of the console and their edge steps taken out. Throws std::runtime_error when the pack
 * is no pack, lacks one of them or one does not decode to sides that are powers of two.
 */
dfs::sys::CloudPair read_clouds(const p4ck::Reader &read, size_t size);

} // namespace df::level
