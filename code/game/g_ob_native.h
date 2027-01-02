// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of ob/ob.c. */
struct ObUnit : GuestCall {
    void bglightRestart();
    void bglightReset();
    void bglightAdd();
    void texinfoRelocate();
    void obRestart();
    void obLoadSetClip();
    void obInstDelete();
    void obInstSetOverrideStates();
    void obRelocate();
    void partSetTextureOffset();
    void obSetTexList();
    void obInstResetOverride();
};

/** Offsets the textures of a model and stores its texture list. */
void setTextureList(GuestCall &c, uint32_t model, uint32_t list, uint32_t offset);
