// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of fx/particle.c. */
struct ParticleUnit : GuestCall {
    void particleGetScale();
    void particleSetViewmask();
    void getlastinusedlist();
    void particleExplosionTick();
};
