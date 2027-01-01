// SPDX-License-Identifier: GPL-3.0-or-later
// The music tracks of the disc as the Ogg Vorbis files of the pack: MUSIC/1001.MSC is
// audio/music/1001.ogg. Vorbis is lossy, so a track does not come back byte for byte. It keeps its
// rate and its exact length, at which the game loops it.
#pragma once
#include "open_pack.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace df::level {

/** The music tracks of a disc. */
struct DiscMusic {
    /** The names of the tracks, such as 1001.MSC. */
    std::vector<std::string> tracks;
    /** Gives the bytes of a track. One thread calls it. */
    std::function<std::vector<uint8_t>(const std::string &)> read;
    /** Hears of each track whose open file is there, and how many are. May be empty. What it throws
     *  ends the export. */
    std::function<void(const std::string &, size_t)> done{};
};

/** The open file of a track of the disc, or nothing for a name that is no track. */
std::optional<std::string> music_path(std::string_view track);

/** The Ogg file of the bytes of a track. Throws std::runtime_error when they hold no frame and when
 *  stop answers true before the end. */
std::vector<uint8_t> ogg_of(std::span<const uint8_t> track, const std::function<bool()> &stop);

/** How close an Ogg file is to the bytes of its track, in decibels of the track over the
 *  difference, 99 at most. Throws std::runtime_error when the file is broken or has another rate or
 *  length. */
double music_match(std::span<const uint8_t> track, std::span<const uint8_t> ogg);

/** Writes the open files of the tracks under root and lists them. A file that is there already and
 *  can be played stays, since no release before the one that writes them had any, so it is from the
 *  player or from a setup that was cut short. Throws std::runtime_error with the name of a track
 *  that does not convert. */
std::vector<Listed> export_music(const std::filesystem::path &root, const DiscMusic &music);

} // namespace df::level
