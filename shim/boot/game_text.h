// SPDX-License-Identifier: GPL-3.0-or-later
// Lays the text files of a launch over the text that the program holds in the memory of the guest.
// For each language the highest of these that has ui/strings/<language>.json gives its text:
//   user/mods/<name>             the mods of the launch, the last name on top
//   ui/strings of the pack       its expansions over its base
//   the program of the disc      what stands in memory already
// A file takes the place of the one beneath it as a whole, so it names every text of the program,
// in the form that packaging/native/ui_strings.h writes. Anything else stops the boot and is named.
#pragma once
#include "qcommon/com_mod.h"
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace df {
class Elf;
}

namespace dfs::text {

/**
 * Writes the changed texts of an edition into the memory of a guest that has its program and has
 * not started. The folder is that of the program, which is a pack when it has a pack.json. In an
 * edition with language tables a changed text moves to memory that no program uses. The edition
 * without tables has it written where it stands, so it may not be longer than the text of the disc.
 * Throws std::runtime_error when a file is not that of the program, or its texts do not fit.
 */
void install(const std::filesystem::path &folder, const ModSet &mods, std::string_view edition,
             const df::Elf &elf, std::span<uint8_t> ram);

/** A digest of the texts that install changed, empty when it changed none. The machines of a match
 *  have the same one, since the texts are in the memory of their guests. */
const std::string &rules();

} // namespace dfs::text
