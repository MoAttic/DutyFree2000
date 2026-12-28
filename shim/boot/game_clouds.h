// SPDX-License-Identifier: GPL-3.0-or-later
// The cloud layers of the menu wallpaper from the disc in the drive.
#pragma once
#include "sys/sys_clouds.h"

/** The two cloud layers of the mounted disc, read once, or null while no disc or folder is mounted
 *  or it holds no front end pack. A pack that does not read throws. */
const dfs::sys::CloudPair *game_menu_clouds();
