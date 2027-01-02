// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of em/dl.c. */
struct DlUnit : GuestCall {
    void dlSetFixedRGBA();
    void dlPushDmaTag();
    void dlPopDmaTag();
    void dlFillRectangle();
};

/** Appends a packet that names a native draw to the draw list of the guest, taking the room for
 *  it as memdbAlloc does. The packet has the shape that dlLabel appends: a DMA ref tag at gfxtag to
 *  a VIF unpack of one A+D write, which the VU1 kicks to the GS. */
void kick_native_draw(GuestCall &call, uint64_t id);
