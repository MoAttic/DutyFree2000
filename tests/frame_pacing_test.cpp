// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "renderer/r_public.h"
#include "ui/ui_options.h"
#include <cassert>

static int test_main() {
    dfs::renderer::FramePacer pacer;
    TsOptions options;
    assert(pacer.due(0, options) && pacer.due(0, options));
    options.cap_policy = 1;
    options.cap_hz = 60;
    constexpr uint64_t tick = 16683333; // NTSC field period in the guest kernel.
    assert(pacer.due(0, options));
    assert(!pacer.due(1, options));
    // A late upload must not cost the following on-time field.
    for (uint64_t i = 1; i <= 600; ++i) {
        const auto arrival = i * tick + (i % 2 ? 1000000 : 0);
        assert(pacer.due(arrival, options));
        assert(!pacer.due(arrival, options));
    }

    // A cap between 30 and 60 Hz must not round down to every other field.
    options.cap_hz = 45;
    int shown = 0;
    for (uint64_t i = 0; i < 600; ++i)
        shown += pacer.due((601 + i) * tick, options);
    assert(shown == 450);

    constexpr uint64_t resume = 3000 * tick;
    assert(pacer.due(resume, options));
    assert(!pacer.due(resume + 1, options));
    options.cap_policy = 2;
    assert(pacer.due(resume + 2, options));
    options.cap_policy = 1;
    assert(pacer.due(resume + 3, options));

    // Arbitrary rates need no table. Fields at 984 Hz held to 37 Hz show about 37 in one second.
    {
        dfs::renderer::FramePacer odd;
        TsOptions fast;
        fast.cap_policy = 1;
        fast.cap_hz = 37;
        constexpr uint64_t field = 1000000000ull / 984;
        int shown_odd = 0;
        for (uint64_t i = 0; i < 984; ++i)
            shown_odd += odd.due(i * field, fast);
        assert(shown_odd >= 35 && shown_odd <= 39);
        // A cap of 984 Hz on fields arriving at 37 Hz shows every one.
        fast.cap_hz = 984;
        dfs::renderer::FramePacer all;
        constexpr uint64_t slow = 1000000000ull / 37;
        int shown_all = 0;
        for (uint64_t i = 0; i < 37; ++i)
            shown_all += all.due(i * slow, fast);
        assert(shown_all == 37);
    }

    // Zero or negative cap_hz must never divide by zero.
    options.cap_policy = 1;
    options.cap_hz = 0;
    assert(pacer.due(resume + 4, options));
    options.cap_hz = -60;
    assert(pacer.due(resume + 5, options));

    // A menu frame waits out the rest of its period, never a fixed sleep on top of the time it took
    // to draw.
    using dfs::sys::menu_wait_ns;
    assert(menu_wait_ns(1000, 1000, tick) == tick);
    assert(menu_wait_ns(1000, 1000 + 10'000'000, tick) == tick - 10'000'000);
    assert(menu_wait_ns(1000, 1000 + tick, tick) == 0);
    assert(menu_wait_ns(1000, 1000 + 3 * tick, tick) == 0);
    // A clock that reads earlier than the start never waits more than one period.
    assert(menu_wait_ns(5000, 1000, tick) == tick);
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
