// SPDX-License-Identifier: GPL-3.0-or-later
// The one timing module: menu periods, gameplay caps and idle waits share it, so they agree.
#include "dfs_check.h"
#include "sys/sys_public.h"
#include "sys/sys_time.h"
#include <cassert>
#include <cstdio>
#include <utility>

using namespace dfs::sys;

namespace {
/** A clock that only its own sleeps move. */
uint64_t g_now = 0;
uint64_t g_oversleep = 0;
uint64_t g_slept = 0;
int g_sleeps = 0, g_naps = 0;
const HostWait kFakeWait{[] { return g_now; },
                         [](uint64_t ns) {
                             ++g_sleeps;
                             g_slept += ns;
                             g_now += ns + g_oversleep;
                         },
                         [] {
                             ++g_naps;
                             g_now += kNapNs;
                         }};

/** Waits from a fresh clock that reads start and whose sleeps run long by oversleep. */
void wait_from(uint64_t start, uint64_t deadline, uint64_t oversleep = 0) {
    g_now = start;
    g_oversleep = oversleep;
    g_slept = 0;
    g_sleeps = g_naps = 0;
    wait_until(deadline, kFakeWait);
}

/** A wait sleeps the coarse part, naps up to the deadline and ends within one nap of it. */
void waits_end_at_the_deadline() {
    wait_from(100, 100);
    assert(g_now == 100 && g_sleeps == 0 && g_naps == 0);
    wait_from(100, 0);
    assert(g_now == 100 && g_sleeps == 0 && g_naps == 0);
    wait_from(0, kSleepMinNs);
    assert(g_sleeps == 0 && g_naps == int(kSleepMinNs / kNapNs) && g_now == kSleepMinNs);
    wait_from(0, 5000000);
    assert(g_sleeps == 1 && g_slept == 5000000 - kSleepMarginNs);
    assert(g_now >= 5000000 && g_now < 5000000 + kNapNs);
    // A sleep that wakes past the deadline takes no nap.
    wait_from(0, 5000000, kSleepMarginNs);
    assert(g_sleeps == 1 && g_naps == 0 && g_now == 5000000);
}
} // namespace

static int test_main() {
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
    for (uint64_t i = 0; i < 100; ++i)
        assert(none.due(i * kNtscFieldNs, 0) && none.due(i * kNtscFieldNs, -5));
    // A cap of half the field rate shows every other field, and menus and gameplay see the same
    // period.
    Pacer half;
    int shown = 0;
    for (uint64_t i = 0; i < 600; ++i)
        shown += half.due(i * kNtscFieldNs, 30);
    assert(shown >= 297 && shown <= 303);
    // Changing the cap restarts the cadence at once.
    Pacer change;
    assert(change.due(0, 30));
    assert(change.due(1, 45));
    assert(change.due(2, 0));

    // The frame cap and the unlock come from one policy. Auto and Max never cap, Fixed holds its
    // rate.
    for (int hz : {-1, 0, 30, 240}) {
        assert(frame_policy(int(CapPolicy::Auto), hz, 1).cap_hz == 0);
        assert(frame_policy(int(CapPolicy::Max), hz, 0).cap_hz == 0);
        assert(frame_policy(int(CapPolicy::Fixed), hz, 0).cap_hz == (hz > 0 ? hz : 0));
        assert(frame_policy(int(CapPolicy::Fixed), hz, 7).vsync &&
               !frame_policy(int(CapPolicy::Fixed), hz, 0).vsync);
    }
    assert(frame_policy(99, 60, 1).cap_hz == 0);
    // The policy drives the pacer: Max shows every field, Fixed 30 shows about half of them.
    Pacer unlocked, fixed;
    int all = 0, held = 0;
    for (uint64_t i = 0; i < 600; ++i) {
        all += unlocked.due(i * kNtscFieldNs, frame_policy(int(CapPolicy::Max), 30, 0).cap_hz);
        held += fixed.due(i * kNtscFieldNs, frame_policy(int(CapPolicy::Fixed), 30, 0).cap_hz);
    }
    assert(all == 600 && held >= 297 && held <= 303);
    // Rates the game never used follow the same arithmetic. Fields arriving at 984 Hz held to 37 Hz
    // show about 37 of them in one second, and fields at 37 Hz held to 984 Hz all show.
    for (auto [field_hz, cap_hz] : {std::pair{984, 37}, std::pair{37, 984}, std::pair{984, 984}}) {
        const uint64_t period = 1000000000ull / uint64_t(field_hz);
        Pacer odd;
        int shown_odd = 0;
        for (int i = 0; i < field_hz; ++i)
            shown_odd += odd.due(uint64_t(i) * period, cap_hz);
        const int expected = cap_hz < field_hz ? cap_hz : field_hz;
        assert(shown_odd >= expected - 2 && shown_odd <= expected + 2);
        // A menu frame keeps to the odd period exactly.
        assert(menu_wait_ns(1000, 1000, period) == period);
        assert(menu_wait_ns(1000, 1000 + period / 2, period) == period - period / 2);
        assert(menu_wait_ns(1000, 1000 + period, period) == 0);
        // The policy holds an odd fixed cap and drops it for Auto and Max.
        assert(frame_policy(int(CapPolicy::Fixed), cap_hz, 0).cap_hz == cap_hz);
        assert(frame_policy(int(CapPolicy::Max), cap_hz, 0).cap_hz == 0);
    }
    // An idle menu redraws once a field: the event wait is the field rounded up to whole
    // milliseconds.
    assert(menu_event_wait_ms() == 17);

    waits_end_at_the_deadline();
    std::printf("time ok\n");
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
