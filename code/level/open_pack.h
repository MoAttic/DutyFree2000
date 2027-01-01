// SPDX-License-Identifier: GPL-3.0-or-later
// The packs of the disc that the game reads from the open files. The setup keeps no copy of one,
// and the game gets it built again from the list in defs/disc.json and the files that it names.
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace df::level {

/** The list of the open files, which open_export.h describes. */
inline constexpr const char *kDiscListFile = "defs/disc.json";

/** The packs of which every file has an open form. */
inline constexpr std::array<std::string_view, 1> kOpenPacks = {"SFX.PAK"};

/** Tells whether the game reads a pack of the disc from the open files. */
constexpr bool is_open_pack(std::string_view name) {
    return std::ranges::find(kOpenPacks, name) != kOpenPacks.end();
}

/** Reads an open file by its path in the pack. Throws std::runtime_error when there is none. */
using OpenFileReader = std::function<std::vector<uint8_t>(const std::string &path)>;

/**
 * Builds a pack of the disc from the text of the list and the open files. Files that nobody changed
 * give the pack the places and the bytes that it has on the disc. Throws std::runtime_error when
 * the list is of another schema or does not name the pack, and names an open file that the game
 * cannot use.
 */
std::vector<uint8_t> build_open_pack(std::string_view list, std::string_view name,
                                     const OpenFileReader &read);

} // namespace df::level
