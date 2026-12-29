// SPDX-License-Identifier: GPL-3.0-or-later
// The kinds of disc files that have an open form in the pack. Each kind converts both ways: the
// setup writes the open file from the one of the disc, and the game reads the disc form that is
// built again from the open file. A new kind is one more entry of the table in open_kinds.cpp.
#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace df::level {

/** An open file and what the game must know of its disc form that an editor cannot say. The note is
 *  empty or a few words of lowercase letters and digits. defs/disc.json keeps it. */
struct OpenFile {
    std::vector<uint8_t> bytes;
    std::string note;
};

/**
 * One kind of disc file. An open file that nobody changed must give a disc form with which the game
 * shows and does the same, and a changed one must give a form the game can read. Both calls throw
 * std::runtime_error for bytes that are no such file.
 */
struct OpenKind {
    std::string_view disc_folder; /**< Where the names of the disc start, such as textures/. */
    std::string_view disc_suffix; /**< How they end, such as .qpm. */
    std::string_view folder;      /**< The same of the open files. */
    std::string_view suffix;
    OpenFile (*open)(std::span<const uint8_t> disc);
    std::vector<uint8_t> (*close)(std::span<const uint8_t> open, std::string_view note);
};

/** Every kind. A name of the disc belongs to the first one that fits. */
std::span<const OpenKind> open_kinds();

} // namespace df::level
