// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_move.h"
#include "g_util.h"
#include <math.h>

/** The positions of the start and end coordinates in a wall record. */
enum { kWallStartX = 1, kWallStartZ = 3, kWallEndX = 5, kWallEndZ = 7 };
