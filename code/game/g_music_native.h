// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of sound/music.c. */
struct MusicUnit : GuestCall {
    void musicGetState();
    void musicSetVol();
    void musicSetFrontEndVolume();
};
