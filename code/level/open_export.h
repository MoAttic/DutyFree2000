// SPDX-License-Identifier: GPL-3.0-or-later
// Writes the open files of the pack from the packs of an extracted disc, one for each file that has
// a kind in open_kinds.h, and defs/disc.json. That file names the schema of the pack and, for each
// pack of the disc and in the order of its directory, the disc name, the open file and the note of
// the kind. A file without a byte has no open file and the note empty:
//   {"schema": 2, "packs": {"MISC.PAK": [
//     {"disc": "textures/0070.qpm", "file": "textures/0070.png", "note": "indexed 3"}]}}
// They are built on the player's machine and are never part of a release or a repository.
#pragma once
#include "open_kinds.h"
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace df::level {

/** What became of the files of the disc. */
struct OpenReport {
    uint32_t converted = 0;
    /** The names of the disc that have no kind yet. */
    std::vector<std::string> closed;
    /** The packs and files that were refused, each with the reason. */
    std::vector<std::string> refused;
    /** The files whose disc form came back with other bytes. Only check_open_files fills it. */
    std::vector<std::string> differing;
};

/** The kind and the open path of a disc name. */
struct OpenPlace {
    const OpenKind *kind = nullptr; /**< Null for a name that has no kind yet. */
    std::string path;               /**< Such as textures/misc/font07.png. */
};

/** Where the open file of a disc name lies. Throws std::runtime_error when the name has a kind but
 *  cannot be a path of a pack. */
OpenPlace open_place(std::string_view disc_name);

/**
 * Converts the files of the packs under root/PAK. Of two files with one name the one the game finds
 * is taken. Throws std::runtime_error, and writes no list, when a file of an open pack
 * (open_pack.h) does not convert both ways. A failed read or write throws std::ios_base::failure.
 */
OpenReport export_open_files(const std::filesystem::path &root);

/** Converts every file of the packs under root/PAK to its open form and back, and writes nothing.
 */
OpenReport check_open_files(const std::filesystem::path &root);

} // namespace df::level
