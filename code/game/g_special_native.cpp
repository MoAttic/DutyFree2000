// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_special_native.h"

/** Clears the level special pointer unless the level restarts. */
void SpecialUnit::specialEnd() {
    if (!word(globals.restart)) {
        slot(globals.levelspecials) = 0;
    }
}
