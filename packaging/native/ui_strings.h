// SPDX-License-Identifier: GPL-3.0-or-later
// The menu and game text of an edition as open files under ui/strings, read from its own program.
// An edition with language tables has one file for each language, whose strings are the texts in
// the order of their numbers:
//   {"language": "english","strings": ["...", ...]}
// USA v1.10 has one language and no table. Its english.json names every text of the read-only data
// by the address of the text:
//   {"language": "english","strings": {"0x00300000": "...", ...}}
// The files are built on the player's machine and are never part of a release or a repository.
#pragma once
#include <filesystem>
#include <string_view>

namespace installer {

/**
 * Writes the text files that a folder lacks, from the program of an edition in it. A file that is
 * there stays, edited or not. Throws std::runtime_error when the program is no such program, and
 * std::ios_base::failure when a file cannot be read or written.
 */
void write_ui_strings(const std::filesystem::path &folder, std::string_view edition,
                      std::string_view program);

} // namespace installer
