// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"
extern "C" {
#include "g_level.h"
}

/** The native functions of lv/lvsetup.c. */
struct LvSetupUnit : GuestCall {
    void lvGetGunComboNums();
    void lvIsValidGunCombo();
    void lvGetARCADESetup();
    void lvGetSTORYSetup();
    void lvGetLevelSetup();
    /** Returns the gun combo list that applies to the current mode. */
    uint32_t combos();
    /** The setup numbers of every level in the edition. */
    LevelSetups setups() const;
};
