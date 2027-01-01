// SPDX-License-Identifier: GPL-3.0-or-later
// The packs of the disc that the game gets from the open files of the installed edition.
#pragma once
#include "iop/cd.h"
#include "qcommon/com_mod.h"
#include <filesystem>
#include <optional>

namespace dfs {

/**
 * Builds the open packs of the edition in a folder for the disc server. An open file comes from the
 * mod in use when that has it, and else from the layers of the pack. Nothing for a program that
 * runs without a pack. A file that is missing or broken throws std::runtime_error with its name.
 */
CdBuild open_pack_build(const std::filesystem::path &folder, std::optional<ModPack> mod);

} // namespace dfs
