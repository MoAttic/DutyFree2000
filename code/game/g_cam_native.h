// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of cam/cam.c. */
struct CamUnit : GuestCall {
    void camGetMode();
    void camSetMode();
};

/** The camera record of the current player. Zero when there is no player yet or the pointer is not
 *  inside RAM. */
uint32_t camera_player(const GuestCall &call);

/** Places in the camera record of a player, from the CamPlayer layout in cam.c, the same in all
 * three editions. */
constexpr uint32_t kPlayerTanX = 0x100, kPlayerFov = 0x104, kPlayerProjection = 0x6e0,
                   kPlayerCombined = 0x6e8, kPlayerSize = 0x6f0;
