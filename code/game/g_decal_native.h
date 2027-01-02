// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of fx/decal.c. */
struct DecalUnit : GuestCall {
    void decalGetRoomFromProp();
    void decalGetBulletTexScaleCol();
};
