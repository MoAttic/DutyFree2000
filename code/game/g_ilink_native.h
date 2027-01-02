// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of ilink/ilink.c. The game was built without a link, so most do nothing. */
struct IlinkUnit : GuestCall {
    void ilinkMake() {}
    void ilinkConnect() {}
    void ilinkTick();
    void ilinkOKToTick();
    void ilinkGetNumLocalPlayers();
    void ilinkSetNumLocalPlayers() {}
    void ilinkGetStartLocalPlayerNum();
    void ilinkIsILinkGame();
};
