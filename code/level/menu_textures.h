// SPDX-License-Identifier: GPL-3.0-or-later
// The letters, arrows, frame and cursors of the menus, read from the player's disc and the mod in
// use. They never leave the player's machine.
#pragma once
#include "sys/sys_menu_art.h"
#include "texture_reader.h"
#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace df::level {

/** Reads bytes of the program file by their guest address. Throws when it holds none there. */
using ProgramReader = std::function<std::span<const uint8_t>(uint32_t address, uint32_t size)>;

/** A letter as the program places it in the texture of its font. */
struct LetterRecord {
    int x = 0, y = 0, width = 0, height = 0;
    /** The lines from the top of the text to the top of the letter. */
    int8_t down = 0;
    int bearing = 0;
    size_t row = 0, column = 0;
};
/** The letters and the pair spacing of one font. */
struct LetterTable {
    std::array<LetterRecord, dfs::sys::kLetters> letters;
    std::array<int, dfs::sys::kKernSide * dfs::sys::kKernSide> kerning{};
};
/** The fonts the menus use, in the order of dfs::sys::MenuFace. */
using LetterTables = std::array<LetterTable, dfs::sys::kMenuFaces>;

/** Reads the letter tables behind the font table of a program at an address. */
LetterTables read_letter_tables(const ProgramReader &program, uint32_t fonts);

/** The largest level of a texture as RGBA texels with full alpha at 255. */
dfs::sys::MenuImage read_picture(const TextureReader &read, const char *name);

/** Makes the art of the menus from the textures of the disc. squarefont is not read: the menus use
 *  it for nothing, and version 2.00 keeps accent marks where its capitals J to Z were. */
dfs::sys::MenuArt read_menu_art(const TextureReader &read, const LetterTables &tables);

/** Makes the sheet of a cursor from its PNG picture and the one for something to press, each 128
 *  pixels square with the tip a sixteenth of its side in from the top left corner. */
dfs::sys::MenuImage cursor_sheet(std::span<const uint8_t> normal, std::span<const uint8_t> hover);

} // namespace df::level
