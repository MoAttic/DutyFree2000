// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of ilink/ilink.c. */
struct IlinkUnit : GuestCall {
    void ilinkOKToTick();
    void ilinkGetNumLocalPlayers();
    void ilinkGetStartLocalPlayerNum();
    void ilinkIsILinkGame();
};
