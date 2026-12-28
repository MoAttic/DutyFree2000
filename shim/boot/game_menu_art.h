// SPDX-License-Identifier: GPL-3.0-or-later
// The clouds, letters, frame and cursors of the menus from the disc in the drive. A mod replaces
// the whole of PAK/MISC.PAK, or one texture by its own path, such as textures/misc/newsfont.qpm.
// The GPU draws the cursors from the open models of the pack (level/cursor_files.h). A mod replaces
// one of those files by its path, or the finished pictures with
// textures/ui/cursor1.png and cursor2.png, each with a _hover picture beside it.
#pragma once
#include "level/menu_textures.h"
#include "sys/sys_clouds.h"
#include <filesystem>

/** The two cloud layers of the mounted disc, read once, or null while no disc or folder is mounted
 *  or it holds no front end pack. A pack that does not read throws. */
const dfs::sys::CloudPair *game_menu_clouds();
/** Gives the menus their art, made from the mounted disc and these letter tables when a menu first
 *  needs it, and their cursors from the pack in a folder. A menu without a disc then stops the game
 *  and names what is missing. */
void game_use_menu_art(const df::level::LetterTables &tables, const std::filesystem::path &folder);
/** Makes the art and draws both cursors now, so that the first menu opens without a wait. Needs the
 *  open display. Does nothing without a disc. */
void game_make_menu_art();
