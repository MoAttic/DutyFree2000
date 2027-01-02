// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of front/mcseq.c, which are all of them. */
struct McseqUnit : GuestCall {
    void mcseqSlotMakeName();
    void mcseqSlotGetLongName();
    void mcseqSlotGetShortName();
    void mcseqTick();
    void mcseqWindowSet();
    void mcseqPageDraw();
    void mcseqPageTick();
    void mcseqWindowOpen();
    void mcseqWindowClose();
    void mcseqGetRequiredSpace();
    void mcseqGetResult();
    void mcseqGetState();
    void mcseqLoad();
    void mcseqSave();
    void mcseqController();
    void mcseqAddOption();
    void mcseqPollLoop();
    void mcseqPollCount();
    void mcseqUnvalidateCards();
    void mcseqGetCurCard();
    void mcseqSetCurCard();
    void mcseqGetNumCards();
    void mcseqMake();
    void mcseqMessage();
    void mcseqGetMsg();
};
