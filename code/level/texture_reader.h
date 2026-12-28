// SPDX-License-Identifier: GPL-3.0-or-later
// Where the textures of the front end come from: the pack of the disc and the files of a mod.
#pragma once
#include "p4ck.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string_view>
#include <vector>

namespace df::level {

/** The pack of the disc that holds the textures of the front end. */
inline constexpr const char *kFrontEndPack = "PAK/MISC.PAK";
/** The most bytes of one of its textures, packed or not. */
inline constexpr size_t kMaxTextureBytes = size_t{4} * 1024 * 1024;

/** Reads the bytes of a texture by its path, such as textures/misc/font07.qpm. Throws
 *  std::runtime_error when there is none. */
using TextureReader = std::function<std::vector<uint8_t>(std::string_view name)>;

/** Reads textures from a pack of this size. Throws when it is no pack. */
inline TextureReader pack_textures(const p4ck::Reader &read, size_t size) {
    return [read, entries = p4ck::directory(read, size)](std::string_view name) {
        return p4ck::file(read, entries, name, kMaxTextureBytes);
    };
}

} // namespace df::level
