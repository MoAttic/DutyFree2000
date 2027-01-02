// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_rtc_native.h"
extern "C" {
#include "g_rtc.h"
}

namespace {
/** Record offsets, sizes and limits of util/rtc.c. */
constexpr int kClockBytes = 8;
constexpr int kClockDayIndex = 5;
constexpr int kClockHourIndex = 3;
constexpr int kClockMonthIndex = 6;
constexpr int kClockYearIndex = 7;
constexpr int kRtcPrintFrameBytes = 32;
} // namespace

/** Turns a clock digit pair into a number. */
void RtcUnit::bcd2int() {
    result(dfs_bcd2int(sarg(0)));
}

/** Turns a number into a clock digit pair. */
void RtcUnit::int2bcd() {
    result(dfs_int2bcd(sarg(0)));
}

/** Turns a clock into the seconds of the game calendar. */
void RtcUnit::clock2u32() {
    result(dfs_clock2u32(memory<uint8_t>(arg(0), kClockBytes)));
}

/** Turns the seconds of the game calendar into a clock. */
void RtcUnit::u322clock() {
    dfs_u322clock(memory<uint8_t>(arg(0), kClockBytes), arg(1));
}

/** Formats a clock value into the shared time buffer, or the invalid text. */
void RtcUnit::rtcFormatTime() {
    auto out = word(globals.rtcBuffer);
    if (arg(0) == UINT32_MAX) {
        nestedCall(globals.printString, kRtcPrintFrameBytes, {out, globals.rtcInvalid});
    } else {
        unsigned char c[kClockBytes];
        dfs_u322clock(c, arg(0));
        nestedCall(globals.printString, kRtcPrintFrameBytes,
                   {out, globals.rtcFormat, c[kClockDayIndex], c[kClockMonthIndex],
                    c[kClockYearIndex], c[kClockHourIndex], c[2], c[1]});
    }
    result(word(globals.rtcBuffer));
}
