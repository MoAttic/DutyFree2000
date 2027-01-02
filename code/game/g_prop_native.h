// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of prop/prop.c. */
struct PropUnit : GuestCall {
    void propNeedsBoundsCalculating();
    void propDoCollisionsCanNotPush();
    void propDoCollisionsCanPush();
    void getPropViewportDrawFlags();
    void doorActivate();
    void doorLock();
    void doorUnlock();
    void doorOpen();
    void doorClose();
    void corpsePropTick();
    void propControlPanelActivated();
    void propGetOriginalWalls();
    void propGetOriginalFloors();
    void propGetName();
    void propSetOb();
    void propSetHandler();
    void getPropType();
    void propNeedsWallsFloorsCalculating();
    void propGfxRoomPreproc();
    void propGfxRoom();
};
