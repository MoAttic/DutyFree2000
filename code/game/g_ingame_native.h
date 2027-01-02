// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of menu/ingame.c. */
struct IngameUnit : GuestCall {
    void aimmode_onchange();
    void crouchmode_onchange();
    void lookahead_onchange();
    void invlook_onchange();
    void autoaim_onchange();
    void vibration_onchange();
    void wpchange_onchange();
};
