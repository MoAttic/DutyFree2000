// SPDX-License-Identifier: GPL-3.0-or-later
// What the game gets from the open files of the installed edition instead of the disc: the packs,
// the music and the region.
#pragma once
#include "iop/cd.h"
#include "qcommon/com_mod.h"
#include "qcommon/com_pack.h"
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace dfs {

/** The disc that the edition in a folder comes from, with the places of its packs. Nothing for a
 *  program that runs without a pack. Throws std::runtime_error for an edition that no release
 *  knows. */
std::optional<CdVolume> edition_volume(const std::filesystem::path &folder);

/**
 * Builds the open packs of the edition in a folder for the disc server. An open file comes from the
 * highest mod in use that has it, and else from the layers of the pack. Nothing for a program that
 * runs without a pack. A file that is missing or broken throws std::runtime_error with its name.
 */
CdBuild open_pack_build(const std::filesystem::path &folder, ModSet mods);

/**
 * Opens the files of the host that stand for files of the disc. One that a mod in use has under
 * its disc path comes first. With an edition in the folder a music track is the Ogg file of the
 * mod, and else of the layers of the pack. A track that has none is not there, and the one of the
 * disc is not taken. Nothing for a program that runs without a pack and without a mod.
 */
CdLookup host_file_lookup(const std::filesystem::path &folder, ModSet mods);

/** The console region of a program, eu or us: that of the edition in the pack.json beside it, and
 *  without a pack that of the program itself. Throws std::runtime_error for an edition that no
 *  release knows. */
std::string console_region(const std::filesystem::path &program);

/** A file of a pack path from the highest mod that has it, else from the highest layer of the pack,
 *  or nothing when neither holds it. Throws when a file is there and cannot be read. */
std::optional<std::vector<uint8_t>> layered_file(const std::optional<PackLayers> &pack,
                                                 const ModSet &mods, const std::string &path);

} // namespace dfs
