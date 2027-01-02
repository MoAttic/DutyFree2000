// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of front/mcseq.c. */
struct McseqUnit : GuestCall {
    void mcseqWindowClose();
    void mcseqGetRequiredSpace();
    void mcseqGetResult();
    void mcseqController();
    void mcseqAddOption();
    void mcseqPollLoop();
    void mcseqPollCount();
    void mcseqUnvalidateCards();
    void mcseqGetCurCard();
    void mcseqSetCurCard();
    void mcseqGetNumCards();
    void mcseqMake();
};
