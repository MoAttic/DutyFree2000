// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of game/game.c. */
struct GameUnit : GuestCall {
    void UnlockCombo();
    void UnlockCombo2();
    void gameGetTeamName();
    void gameFormatBagTagTime();
    void gameFormatTime();
    void gameModeDisplayRank();
};
