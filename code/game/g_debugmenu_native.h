// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of menu/debugmenu.c. */
struct DebugMenuUnit : GuestCall {
    void debugmenuSetJoyMode();
    void debugmenuGetJoyMode();
    void startmoveview();
    void startgameview();
    void startthirdpersonview();
    void cyclepropview();
    void getpropview();
    void toggleinvincible();
    void notdone();
    void getmoveview();
    void getgameview();
    void getthirdpersonview();
    void getdisplaypos();
    void toggledisplaypos();
    void getinvincible();
    void getinvisible();
    void toggleinvisible();
    void getcollisions();
    void togglecollisions();
    void getdisplayspeed();
    void toggledisplayspeed();
    void getdisplayperfstats();
    void toggledisplayperfstats();
    void getdisplayrooms();
    void toggledisplayrooms();
    void getviewportals();
    void toggleviewportals();
    void getviewportalrects();
    void toggleviewportalrects();
    void getviewfloors();
    void toggleviewfloors();
    void getviewwalls();
    void toggleviewwalls();
    void getviewvolumes();
    void toggleviewvolumes();
    void getviewguns();
    void toggleviewguns();
    void getviewbg();
    void toggleviewbg();
    void getpadlinkedit();
    void togglepadlinkedit();
    void getpropedit();
    void togglepropedit();
    void getturtlecpu();
    void toggleturtlecpu();
    void getturtlegs();
    void toggleturtlegs();
    /** Returns the menu text word that shows a setting as on or off. */
    void menuText(bool enabled);
};
