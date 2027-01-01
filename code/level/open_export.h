// SPDX-License-Identifier: GPL-3.0-or-later
// Writes the open files of the pack from the packs of an extracted disc, one for each file that has
// a kind in open_kinds.h, and defs/disc.json. That file names the schema of the pack and, for each
// pack of the disc and in the order of its directory, the disc name, the open file and the note of
// the kind. A file without a byte has no open file and the note empty:
//   {"schema": 6,"packs": {"MISC.PAK": [
//     {"disc": "textures/0070.qpm", "file": "textures/0070.png", "note": "indexed 3"}]}}
// Files of the disc with one name and the same bytes share their open file. One with other bytes
// has its own, with a number, such as audio/sfx/gong.2.wav.
// Beside the packs the list names the music tracks as MUSIC, such as 1001.MSC with
// audio/music/1001.ogg. music_ogg.h describes them.
// They are built on the player's machine and are never part of a release or a repository.
#pragma once
#include "music_ogg.h"
#include "open_kinds.h"
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace df::level {

/** What became of the files of the disc. */
struct OpenReport {
    /** The open files of an export, its music too, or the files of the packs that a check
     *  converted. */
    uint32_t converted = 0;
    /** The names of the disc that have no kind yet. */
    std::vector<std::string> closed;
    /** The packs and files that were refused, each with the reason. */
    std::vector<std::string> refused;
    /** The files whose disc form came back with other bytes, the open packs that are not built as
     *  the disc has them and the music tracks whose open file is not close to them. Only
     *  check_open_files fills it. */
    std::vector<std::string> differing{};
    /** The music tracks that a check compared, and the match of the one that is the least close, in
     *  decibels. */
    size_t tracks = 0;
    double least_match = 0;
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
 * Converts the files of the packs under root/PAK and the music. Beside a list of a kept schema
 * (open_pack.h) only what became open since is converted. Every other open file then stays as it
 * is, and so does an edited one that the game can use. Throws std::runtime_error, and writes no
 * list, when a file of an open pack does not convert both ways or a track does not convert. A
 * failed read or write throws std::ios_base::failure.
 */
OpenReport export_open_files(const std::filesystem::path &root, const DiscMusic &music);

/** Converts every file of the packs under disc/PAK to its open form and back. Then builds each open
 *  pack among them from the open files under root, and holds its files and their places to those of
 *  the disc. The open file of each music track has to have its rate and its length and to sound
 *  like it. Writes nothing. */
OpenReport check_open_files(const std::filesystem::path &root, const std::filesystem::path &disc,
                            const DiscMusic &music);

} // namespace df::level
