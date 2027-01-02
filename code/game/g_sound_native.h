// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of sound/sound.c. */
struct SoundUnit : GuestCall {
    void soundSelectBuffer();
    void soundResetBuffer();
    void soundCreateBuffer();
    void soundSetChannel();
    void soundBatchAdd();
    void soundBatchReset();
    void soundCalcVol();
    void soundTick();
};
