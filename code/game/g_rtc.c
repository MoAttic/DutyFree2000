// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_rtc.h"

/** The shift and the mask of the high and low digit of a packed decimal byte. */
enum { kBcdShift = 4, kBcdLowMask = 15 };

/** The decimal base of one digit and the base of one packed digit. */
enum { kDecimalBase = 10, kPackedBase = 16 };

/** The byte positions of the clock fields. The status and pad bytes sit between them. */
enum {
    kClockSecond = 1,
    kClockMinute = 2,
    kClockHour = 3,
    kClockDay = 5,
    kClockMonth = 6,
    kClockYear = 7
};

/** The units of the clock count: seconds in a minute, minutes in an hour and so on. */
enum {
    kSecondsPerMinute = 60,
    kMinutesPerHour = 60,
    kHoursPerDay = 24,
    kDaysPerMonth = 31,
    kMonthsPerYear = 12
};

// The game uses twelve months of 31 days and skips the status and pad bytes.
/** Converts a packed decimal byte to its number. */
int dfs_bcd2int(int n) {
    return (int)((unsigned)(n >> kBcdShift) * kDecimalBase + (n & kBcdLowMask));
}
/** Converts a number to a packed decimal byte. */
int dfs_int2bcd(int n) {
    return (int)((unsigned)(n / kDecimalBase) * kPackedBase + (unsigned)(n % kDecimalBase));
}
/** Reads one packed decimal clock byte as an unsigned number. */
static unsigned int digits(unsigned char byte) {
    return (unsigned int)dfs_bcd2int(byte);
}
/** Packs an unsigned number into one decimal clock byte. */
static unsigned char packed(unsigned int value) {
    return (unsigned char)dfs_int2bcd((int)value);
}
/** Converts the clock bytes to a count of seconds on the game calendar. */
unsigned int dfs_clock2u32(const unsigned char *c) {
    unsigned int t = digits(c[kClockYear]);
    t = t * kMonthsPerYear + digits(c[kClockMonth]);
    t = t * kDaysPerMonth + digits(c[kClockDay]);
    t = t * kHoursPerDay + digits(c[kClockHour]);
    t = t * kMinutesPerHour + digits(c[kClockMinute]);
    return t * kSecondsPerMinute + digits(c[kClockSecond]);
}
/** Converts a count of seconds on the game calendar to the clock bytes. */
void dfs_u322clock(unsigned char *c, unsigned int t) {
    c[kClockSecond] = packed(t % kSecondsPerMinute);
    t /= kSecondsPerMinute;
    c[kClockMinute] = packed(t % kMinutesPerHour);
    t /= kMinutesPerHour;
    c[kClockHour] = packed(t % kHoursPerDay);
    t /= kHoursPerDay;
    c[kClockDay] = packed(t % kDaysPerMonth);
    t /= kDaysPerMonth;
    c[kClockMonth] = packed(t % kMonthsPerYear);
    c[kClockYear] = packed(t / kMonthsPerYear);
}
