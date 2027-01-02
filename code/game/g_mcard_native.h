// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of mcard/mcard.c. */
struct McardUnit : GuestCall {
    void mcardIconClusters();
    void mcardCheckCards();
    void mcardSelectCard();
    void mcardFormat();
    void mcardGetEntSpace();
    void mcardGetResult();
    void memcardFileSize();
};
