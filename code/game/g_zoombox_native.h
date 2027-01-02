// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of front/zoombox.c. */
struct ZoomBoxUnit : GuestCall {
    void zoomboxInit();
    void zoomboxSet();
    void zoomboxTick();
};
