// SPDX-License-Identifier: GPL-3.0-or-later
// The packs of the disc that the game reads from the open files. The setup keeps no copy of one,
// and the game gets it built again from the list in defs/disc.json and the files that it names.
#pragma once
#include "p4ck.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace df::level {

/** The list of the open files, which open_export.h describes. */
inline constexpr const char *kDiscListFile = "defs/disc.json";

/** A pack of which every file has an open form. */
struct OpenPack {
    std::string_view name;
    int since;     /**< The first pack schema that had it open. */
    uint32_t room; /**< The most bytes of a pack that the game keeps whole in memory. 0 for one of
                        which it reads each file from the disc. */
};
/** Every pack of the disc: the animations, the levels, the files of the main menu, the textures
 *  with the small records of the game, the models and the sounds. The rooms are the sizes that the
 *  two packs have on the disc of each edition, since the game ends when its memory is full. */
inline constexpr std::array<OpenPack, 6> kOpenPacks = {{{"ANIM.PAK", 5, 6800436},
                                                        {"BG.PAK", 3, 0},
                                                        {"FRONTEND.PAK", 5, 18525772},
                                                        {"MISC.PAK", 4, 0},
                                                        {"OB.PAK", 3, 0},
                                                        {"SFX.PAK", 2, 0}}};

/** What the list names the music tracks of the disc by, and the first pack schema that had them as
 *  open files. */
inline constexpr std::string_view kMusicList = "MUSIC";
inline constexpr int kMusicSince = 6;

/** The first schema whose open files stay in use, as those of every later one do. */
inline constexpr int kFirstKeptSchema =
    std::ranges::min_element(kOpenPacks, {}, &OpenPack::since)->since;

/** Tells whether the game reads a pack of the disc from the open files. */
constexpr bool is_open_pack(std::string_view name) {
    return std::ranges::find(kOpenPacks, name, &OpenPack::name) != kOpenPacks.end();
}

/** The room of a pack that the game keeps whole in memory, or 0 for any other. */
constexpr uint32_t room_of(std::string_view name) {
    const auto pack = std::ranges::find(kOpenPacks, name, &OpenPack::name);
    return pack == kOpenPacks.end() ? 0 : pack->room;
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

/** The packs, and the music, of a list of an earlier schema whose open files stay as they are: all
 *  but those that became open since. Nothing for a list from before the first kept schema and for
 *  any other text. */
std::map<std::string, std::vector<Listed>> kept_packs(std::string_view list);

/** The form that a listed file has on the disc. Throws std::runtime_error and names an open file
 *  that the game cannot use. */
std::vector<uint8_t> disc_form(const Listed &listed, const OpenFileReader &read);

/** Plans a pack of the disc as the game reads it. Throws std::runtime_error when it is larger than
 *  the memory that the game has for it. */
p4ck::Plan plan_pack(std::string_view name, std::span<const p4ck::Planned> files);

/**
 * Builds a pack of the disc from the text of the list and the open files. Files that nobody changed
 * give the pack the places and the bytes that it has on the disc. Throws std::runtime_error when
 * the list is of another schema or does not name the pack, when the pack is larger than the memory
 * that the game has for it, and names an open file that the game cannot use.
 */
std::vector<uint8_t> build_open_pack(std::string_view list, std::string_view name,
                                     const OpenFileReader &read);

} // namespace df::level
