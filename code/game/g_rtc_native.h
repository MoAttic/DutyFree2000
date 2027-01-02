// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of util/rtc.c. */
struct RtcUnit : GuestCall {
    void bcd2int();
    void int2bcd();
    void clock2u32();
    void u322clock();
    void getHoursMinutesSeconds();
    void rtcGetTime();
    void rtcFormatTime();
};
