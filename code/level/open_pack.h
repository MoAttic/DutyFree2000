// SPDX-License-Identifier: GPL-3.0-or-later
// The packs of the disc that the game reads from the open files. The setup keeps no copy of one,
// and the game gets it built again from the list in defs/disc.json and the files that it names.
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace df::level {

/** The list of the open files, which open_export.h describes. */
inline constexpr const char *kDiscListFile = "defs/disc.json";

/** The packs of which every file has an open form: the levels, the models and the sounds. */
inline constexpr std::array<std::string_view, 3> kOpenPacks = {"BG.PAK", "OB.PAK", "SFX.PAK"};

/** The one earlier schema whose open files stay in use, and the packs that became open after it. */
inline constexpr int kKeptSchema = 2;
inline constexpr std::array<std::string_view, 2> kOpenedSince = {"BG.PAK", "OB.PAK"};

/** Tells whether the game reads a pack of the disc from the open files. */
constexpr bool is_open_pack(std::string_view name) {
    return std::ranges::find(kOpenPacks, name) != kOpenPacks.end();
}

/** Tells whether a pack became open after the schema whose files stay in use. */
constexpr bool is_opened_since(std::string_view name) {
    return std::ranges::find(kOpenedSince, name) != kOpenedSince.end();
}

/** A file of a pack as the list names it. The path of a file without a byte is empty. */
struct Listed {
    std::string disc, file, note;
};

/** Reads an open file by its path in the pack. Throws std::runtime_error when there is none. */
using OpenFileReader = std::function<std::vector<uint8_t>(const std::string &path)>;

/** The files of a pack in the order of its directory, from the text of the list. Throws
 *  std::runtime_error when the list is of another schema or does not name the pack. */
std::vector<Listed> listed_files(std::string_view list, std::string_view name);

/** The packs of a list of the kept schema whose open files stay as they are. Nothing for any other
 *  text. */
std::map<std::string, std::vector<Listed>> kept_packs(std::string_view list);

/** The form that a listed file has on the disc. Throws std::runtime_error and names an open file
 *  that the game cannot use. */
std::vector<uint8_t> disc_form(const Listed &listed, const OpenFileReader &read);

/**
 * Builds a pack of the disc from the text of the list and the open files. Files that nobody changed
 * give the pack the places and the bytes that it has on the disc. Throws std::runtime_error when
 * the list is of another schema or does not name the pack, and names an open file that the game
 * cannot use.
 */
std::vector<uint8_t> build_open_pack(std::string_view list, std::string_view name,
                                     const OpenFileReader &read);

} // namespace df::level
