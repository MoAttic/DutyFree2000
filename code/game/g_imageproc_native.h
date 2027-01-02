// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of fx/imageproc.c. */
struct ImageProcUnit : GuestCall {
    void ipIsFisheyeOn();
    void ipTick();
    void ipGfx();
};
