// SPDX-License-Identifier: GPL-3.0-or-later
// The packs of an extracted disc as the setup reads them, the open files of an edition, and the
// files that the setup writes from both.
#pragma once
#include "open_pack.h"
#include "p4ck.h"
#include <cstdint>
#include <filesystem>
#include <istream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace df::level {

/** One open pack and its directory. */
struct PackFile {
    std::unique_ptr<std::istream> in;
    std::vector<p4ck::Entry> entries;
};

/** Opens a pack. Nothing for a file that is no pack, which the game passes over too. Throws
 *  std::runtime_error when its directory is broken and std::ios_base::failure when a read fails. */
std::optional<PackFile> open_pack(const std::filesystem::path &path);

/** The unpacked bytes of an entry. Throws std::runtime_error when it is above 64 MiB or broken. */
std::vector<uint8_t> load_entry(const PackFile &pack, const p4ck::Entry &entry);

/** The packs under root/PAK in the order the game searches them: MISC, BG, OB, SFX, and then the
 *  others by name. None without that folder, since an edition needs none of them. */
std::vector<std::filesystem::path> packs_of(const std::filesystem::path &root);

/** The name on the disc of a file under root/PAK. */
std::string name_on_disc(const std::filesystem::path &path);

/** Reads the open files of the edition in a folder, without those of a mod or an expansion. */
OpenFileReader files_under(const std::filesystem::path &root);

/** The files that the list of the edition in a folder names for a pack of the disc. Throws
 *  std::runtime_error when there is no such list. */
std::vector<Listed> listed_in(const std::filesystem::path &root, std::string_view name);

/** The disc form of a file that such a list names for a pack. Throws std::runtime_error when it
 * names no such file. */
std::vector<uint8_t> listed_form(const std::filesystem::path &root, std::string_view pack,
                                 std::string_view name);

/** Writes a file. Throws std::ios_base::failure when that fails. */
void write_file(const std::filesystem::path &path, const std::vector<uint8_t> &bytes);

/** A pack entry name in lower case. */
std::string lower(std::string name);

} // namespace df::level
