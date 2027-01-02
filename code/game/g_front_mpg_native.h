// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of front/front_mpg.c. */
struct FrontMpgUnit : GuestCall {
    void setStates();
    void pageRoot();
    void pageOut();
    void pageIn();
    void makemtreeTitle();
    void pageSetTitle();
    void pageSet();
    void splitMessageClear();
    void fxSelectCharLeft();
    void fxSelectCharRight();
    void botsetInit();
    void drawChar();
    /** The idle timer of the title screen over the demos of the host. The position in the list is
     * the guest's own demo counter, so a saved state holds it. */
    void demoplaybackTick();
};
