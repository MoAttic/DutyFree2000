// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of gun/gun.c. */
struct GunUnit : GuestCall {
    void chrMuzzleFlash();
    void gunChrMuzzleOff();
    void gunShouldKeepWithNoAmmo();
    void gunCanDetonateMines();
    void gunLeftHandAble();
    void gunRightHandAble();
    void gunLeftHandActive();
    void gunRightHandActive();
    void gunBothHandsActive();
    void gunDoesAutoAim();
    void gunSetAmmoToMax();
    /** Reads one field of a gun combo, whose width depends on the game version. */
    int32_t comboField(uint32_t combo, unsigned field) const;
};
