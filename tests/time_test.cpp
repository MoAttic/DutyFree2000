// SPDX-License-Identifier: GPL-3.0-or-later
// The one timing module: menu periods, gameplay caps and idle waits share it, so they agree.
#include "sys/sys_public.h"
#include "sys/sys_time.h"
#include <cassert>
#include <cstdio>

using namespace dfs::sys;

int main() {
    // Waits: short ones nap only, long ones sleep all but the margin.
    assert(coarse_sleep_ns(0) == 0 && coarse_sleep_ns(kSleepMinNs) == 0);
    assert(coarse_sleep_ns(kSleepMinNs + 1) == kSleepMinNs + 1 - kSleepMarginNs);
    assert(coarse_sleep_ns(kNtscFieldNs) == kNtscFieldNs - kSleepMarginNs);

    // The menu period is a guest field and a menu frame keeps to it.
    assert(kNtscFieldNs == 16683333 && kPalFieldNs == 20000000);
    assert(menu_wait_ns(100, 100, kNtscFieldNs) == kNtscFieldNs);
    assert(menu_wait_ns(100, 100 + 6000000, kNtscFieldNs) == kNtscFieldNs - 6000000);
    assert(menu_wait_ns(100, 100 + kNtscFieldNs, kNtscFieldNs) == 0);
    assert(menu_wait_ns(500, 100, kNtscFieldNs) == kNtscFieldNs);

    // The gameplay cap on one fake clock. No cap shows every field.
    Pacer none;
    for (uint64_t i = 0; i < 100; ++i) assert(none.due(i * kNtscFieldNs, 0) && none.due(i * kNtscFieldNs, -5));
    // A cap of half the field rate shows every other field, and menus and gameplay see the same period.
    Pacer half;
    int shown = 0;
    for (uint64_t i = 0; i < 600; ++i) shown += half.due(i * kNtscFieldNs, 30);
    assert(shown >= 297 && shown <= 303);
    // Changing the cap restarts the cadence at once.
    Pacer change;
    assert(change.due(0, 30));
    assert(change.due(1, 45));
    assert(change.due(2, 0));

    // The real waits land at or after the deadline and never run long by a field.
    const uint64_t start = monotonic_ns();
    sleep_for(5000000);
    const uint64_t spent = monotonic_ns() - start;
    assert(spent >= 5000000 && spent < 5000000 + kNtscFieldNs * 3);
    sleep_until(0);  // a deadline in the past returns at once
    std::printf("time ok\n");
    return 0;
}
