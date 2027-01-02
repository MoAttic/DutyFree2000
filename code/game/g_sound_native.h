// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of sound/sound.c, which are all of them. */
struct SoundUnit : GuestCall {
    void soundMake();
    void soundSelectBuffer();
    void soundResetBuffer();
    void soundCreateBuffer();
    void soundRestart();
    void soundReset();
    void soundRestartAfter();
    void soundResetAfter();
    void soundPreload();
    void soundEnd();
    void soundSetChannel();
    void soundBatchAdd();
    void soundBatchExec();
    void soundBatchReset();
    void soundCalcVol();
    void announceTick();
    void soundTick();
    void soundLoad();
    void soundStop();
    void soundDelayStop();
    void soundStart();
    void getNextChannel();
    void soundStartRange();
    void soundDelayStartEx();
    void soundStartLoop();
    void soundStartLoopRange();
    void soundSetLoopPos();
    void soundAddPreLoad();
};

/** Prints the sound state under the name of what changed it, when the diagnostics ask for it. */
void sound_changed(const char *what);
