// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_rtc_native.h"
extern "C" {
#include "g_rtc.h"
}
#include <array>

namespace {
/** Record offsets, sizes and limits of util/rtc.c. */
constexpr int kClockBytes = 8;
constexpr int kClockDayIndex = 5;
constexpr int kClockHourIndex = 3;
constexpr int kClockMonthIndex = 6;
constexpr int kClockYearIndex = 7;

/** The one time that the clock of the console shows, in Japan, so that two runs never differ: the
 *  first of March 2004, 12:15:30. Every pair of digits is one byte, and the first and the fifth
 * byte hold no time. */
constexpr std::array<uint8_t, kClockBytes> kConsoleClock = {0, 0x30, 0x15, 0x12,
                                                            0, 0x01, 0x03, 0x04};
/** The same time in the zone of the console, which is nine hours behind. The first American release
 *  shows the time of Japan. */
constexpr uint8_t kLocalHour = 0x03;

/** The places of a time in its text, by the byte of the clock and the sign after it. */
struct ClockPart {
    int byte;
    char after;
};
constexpr std::array<ClockPart, 6> kClockText = {{{kClockDayIndex, '/'},
                                                  {kClockMonthIndex, '/'},
                                                  {kClockYearIndex, ' '},
                                                  {kClockHourIndex, ':'},
                                                  {2, ':'},
                                                  {1, '\0'}}};

/** A time as its text, day first. */
std::string clock_text(uint32_t time) {
    constexpr std::string_view digits = "0123456789abcdef";
    constexpr uint32_t kDigitBits = 4, kDigitMask = 15;
    std::array<uint8_t, kClockBytes> clock{};
    dfs_u322clock(clock.data(), time);
    std::string text;
    for (const ClockPart &part : kClockText) {
        const uint32_t pair = clock.at(static_cast<size_t>(part.byte));
        text += digits[pair >> kDigitBits];
        text += digits[pair & kDigitMask];
        text += part.after;
    }
    return text;
}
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

/** Writes the hour, the minute and the second of the clock to three words. */
void RtcUnit::getHoursMinutesSeconds() {
    int out = 0;
    for (const int byte : {kClockHourIndex, 2, 1}) {
        slot(arg(out++)) =
            static_cast<uint32_t>(dfs_bcd2int(kConsoleClock.at(static_cast<size_t>(byte))));
    }
}

/** Returns the time of the clock in seconds of the game calendar. */
void RtcUnit::rtcGetTime() {
    auto clock = kConsoleClock;
    if (!globals.earlyUS) {
        clock[kClockHourIndex] = kLocalHour;
    }
    result(dfs_clock2u32(clock.data()));
}

/** Writes a time into the shared text, or that it is invalid. */
void RtcUnit::rtcFormatTime() {
    const std::string text =
        arg(0) == UINT32_MAX ? std::string("Invalid") + '\0' : clock_text(arg(0));
    const uint32_t out = word(globals.rtcBuffer);
    std::memcpy(memory<char>(out, static_cast<uint32_t>(text.size())), text.data(), text.size());
    result(out);
}
