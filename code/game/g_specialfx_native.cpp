// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_specialfx_native.h"

/** Frees an effect spawn slot by marking it empty. */
void SpecialFxUnit::specialfxFreeSpawn() {
    if (arg(0)) {
        slot(arg(0)) = UINT32_MAX;
    }
}
