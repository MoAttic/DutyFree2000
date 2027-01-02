// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_mm_menus_native.h"

/** Returns the tune number the display table maps the current tune to. */
void MmMenusUnit::mmGetTuneNum() {
    result(*memory<uint8_t>(globals.disptunenums + word(globals.gv_tune)));
}
