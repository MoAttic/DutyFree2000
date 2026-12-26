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

void a_past_deadline_waits_not_at_all() {
    for (const uint64_t deadline : {100u, 0u}) {
        wait_from(100, deadline);
        assert(g_now == 100 && g_sleeps == 0 && g_naps == 0);
    }
}

void a_short_wait_only_naps() {
    wait_from(0, kSleepMinNs);
    assert(g_sleeps == 0 && g_naps == int(kSleepMinNs / kNapNs) && g_now == kSleepMinNs);
}

void a_long_wait_sleeps_all_but_the_margin() {
    wait_from(0, 5000000);
    assert(g_sleeps == 1 && g_slept == 5000000 - kSleepMarginNs);
}

void a_long_wait_ends_within_a_nap_of_the_deadline() {
    wait_from(0, 5000000);
    assert(g_now >= 5000000 && g_now < 5000000 + kNapNs);
}

void a_late_wake_takes_no_nap() {
    wait_from(0, 5000000, kSleepMarginNs);
    assert(g_sleeps == 1 && g_naps == 0 && g_now == 5000000);
}

void only_a_long_wait_has_a_coarse_part() {
    assert(coarse_sleep_ns(0) == 0 && coarse_sleep_ns(kSleepMinNs) == 0);
    assert(coarse_sleep_ns(kSleepMinNs + 1) == kSleepMinNs + 1 - kSleepMarginNs);
    assert(coarse_sleep_ns(kNtscFieldNs) == kNtscFieldNs - kSleepMarginNs);
}

void the_menu_period_is_a_guest_field() {
    assert(kNtscFieldNs == 16683333 && kPalFieldNs == 20000000);
}

void a_menu_frame_waits_out_its_period() {
    assert(menu_wait_ns(100, 100, kNtscFieldNs) == kNtscFieldNs);
    assert(menu_wait_ns(100, 100 + 6000000, kNtscFieldNs) == kNtscFieldNs - 6000000);
    assert(menu_wait_ns(100, 100 + kNtscFieldNs, kNtscFieldNs) == 0);
    assert(menu_wait_ns(500, 100, kNtscFieldNs) == kNtscFieldNs);
}

void no_cap_shows_every_field() {
    Pacer none;
    for (uint64_t i = 0; i < 100; ++i)
        assert(none.due(i * kNtscFieldNs, 0) && none.due(i * kNtscFieldNs, -5));
}

void half_the_field_rate_shows_every_other_field() {
    Pacer half;
    int shown = 0;
    for (uint64_t i = 0; i < 600; ++i)
        shown += half.due(i * kNtscFieldNs, 30);
    assert(shown >= 297 && shown <= 303);
}

void a_new_cap_restarts_the_cadence() {
    Pacer change;
    assert(change.due(0, 30));
    assert(change.due(1, 45));
    assert(change.due(2, 0));
}

void only_a_fixed_cap_holds_a_rate() {
    for (int hz : {-1, 0, 30, 240}) {
        assert(frame_policy(int(CapPolicy::Auto), hz, 1).cap_hz == 0);
        assert(frame_policy(int(CapPolicy::Max), hz, 0).cap_hz == 0);
        assert(frame_policy(int(CapPolicy::Fixed), hz, 0).cap_hz == (hz > 0 ? hz : 0));
    }
    assert(frame_policy(99, 60, 1).cap_hz == 0);
}

void the_policy_keeps_the_vsync_choice() {
    assert(frame_policy(int(CapPolicy::Fixed), 30, 7).vsync);
    assert(!frame_policy(int(CapPolicy::Fixed), 30, 0).vsync);
}

/** Rates the game never used: fields at 984 Hz held to 37 Hz show about 37 in one second. */
void odd_rates_show_the_lower_of_field_and_cap() {
    for (auto [field_hz, cap_hz] : {std::pair{984, 37}, std::pair{37, 984}, std::pair{984, 984}}) {
        const uint64_t period = 1000000000ull / uint64_t(field_hz);
        Pacer odd;
        int shown = 0;
        for (int i = 0; i < field_hz; ++i)
            shown += odd.due(uint64_t(i) * period, cap_hz);
        const int expected = cap_hz < field_hz ? cap_hz : field_hz;
        assert(shown >= expected - 2 && shown <= expected + 2);
    }
}

void a_menu_frame_keeps_an_odd_period_exactly() {
    const uint64_t period = 1000000000ull / 984;
    assert(menu_wait_ns(1000, 1000, period) == period);
    assert(menu_wait_ns(1000, 1000 + period / 2, period) == period - period / 2);
    assert(menu_wait_ns(1000, 1000 + period, period) == 0);
}

void an_idle_menu_wakes_once_a_field() {
    assert(menu_event_wait_ms() == 17);
}
} // namespace

int main() {
    test_begin();
    a_past_deadline_waits_not_at_all();
    a_short_wait_only_naps();
    a_long_wait_sleeps_all_but_the_margin();
    a_long_wait_ends_within_a_nap_of_the_deadline();
    a_late_wake_takes_no_nap();
    only_a_long_wait_has_a_coarse_part();
    the_menu_period_is_a_guest_field();
    a_menu_frame_waits_out_its_period();
    no_cap_shows_every_field();
    half_the_field_rate_shows_every_other_field();
    a_new_cap_restarts_the_cadence();
    only_a_fixed_cap_holds_a_rate();
    the_policy_keeps_the_vsync_choice();
    odd_rates_show_the_lower_of_field_and_cap();
    a_menu_frame_keeps_an_odd_period_exactly();
    an_idle_menu_wakes_once_a_field();
    std::printf("time ok\n");
    return test_finish();
}
