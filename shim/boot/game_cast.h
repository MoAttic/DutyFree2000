// SPDX-License-Identifier: GPL-3.0-or-later
// Brings the characters of the packs into the game before it starts: their files, their rows in the
// tables of the guest and their voices.
#pragma once
#include "boot/cast_files.h"
#include "g_public.h"
#include "level/body_pose.h"
#include "qcommon/com_cast.h"
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace dfs::cast {

/** The characters as the game takes them. */
struct Roster {
    std::vector<GameCastRow> rows;
    /** The place in the cast of the character of each row. */
    std::vector<size_t> members;
    Files files;
    /** One line for each character and each sound that was left out, with the reason. */
    std::vector<std::string> faults;
    /** What another machine must have too, for both to play one match. */
    std::string rules;
};

/** Gives each character a row, its files and its share of the sounds. A character that does not fit
 *  is left out alone. */
Roster make_roster(const Cast &cast, const df::level::BodyPose &rest);

/** Reads the packs of a folder and hands their characters to the guest, whose program lies in ram
 *  and has not started. Prints what was left out. Call it once the disc is open. */
void install(const std::filesystem::path &packs, uint8_t *ram);

/** The rules of the characters that were installed. */
const std::string &rules();

} // namespace dfs::cast
