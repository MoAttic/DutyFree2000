// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of pad/pad.c. */
struct PadUnit : GuestCall {
    void padEnd();
    void padFileInName();
    void padFileOutName();
    void deletelink();
    void deletepad();
    void newlink();
    void createlink();
    void hr_initroutes();
    void hr_findroute();
    void hr_findroutetohall();
    void findlink();
    void padNumFromExtref();
    void padGetLinkNum();
    void findpadslinked2pad();
    void padvalid();
    void counthallpads();
    void padFlagsToString();
    void padTogglePadFlag();
    void linkEnable();
    void linkDisable();
    /** Walks the hall route list for a destination or a hall number. */
    void routeSearch(bool byHall);
};
