// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of fx/roomlight.c. */
struct RoomLightUnit : GuestCall {
    void roomlightEnd();
    void roomlightGetRoomColourIntensity();
    void roomlightSet();
};
