// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of sound/music.c, which are all of them. */
struct MusicUnit : GuestCall {
    void musicOpen();
    void musicClose();
    void musicGetState();
    void musicStart();
    void musicStop();
    void musicPrintState();
    void musicDefinitelyStopped();
    void musicStopClose();
    void musicSetVol();
    void musicSetFrontEndVolume();
    void musicMake();
    void musicRestart();
    void musicReset();
    void musicEnd();
    void musicTick();
};
