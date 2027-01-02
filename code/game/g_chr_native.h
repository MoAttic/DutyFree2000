// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of chr/chr.c. */
struct ChrUnit : GuestCall {
    void chrConfirmLastHitPart();
    void chrGetLastHitPart();
    void chrSetLastHitPart();
    void chrCountKills();
    void chrCountLosses();
    void teamGetScore();
    void chrGetScore();
    void chrGetScale();
    void chrGetChrHeadPropUse();
    void chrGetChrHeadProp();
};
