// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"
extern "C" {
#include "g_level.h"
}

/** The native functions of lv/lv.c. */
struct LvUnit : GuestCall {
    void lvGetNumFromName();
    void lvGetNameFromNum();
    void lvGetSkyPropNum();
    void lvGetGlowTexNum();
    void lvGetBgCol();
    void lvGetTuneNum();
    /** The level table with the names of the language in play. */
    LevelTable levels();
    /** Returns one column of the level in play. */
    void levelField(LevelField field);
};
