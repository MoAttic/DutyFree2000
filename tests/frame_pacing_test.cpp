// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "renderer/r_public.h"
#include "ui/ui_options.h"
#include <cassert>

static int test_main() {
    dfs::renderer::FramePacer pacer;
    TsOptions options;
    // Auto on a display that reports no refresh rate skips no field.
    options.frame_limit = kFrameLimitAuto;
    assert(pacer.due(0, options, 0) && pacer.due(0, options, 0));
    options.frame_limit = 60;
    constexpr uint64_t tick = 16683333; // NTSC field period in the guest kernel.
    constexpr uint32_t kDisplayMhz = 60000;
    assert(pacer.due(0, options, kDisplayMhz));
    assert(!pacer.due(1, options, kDisplayMhz));
    // A late upload must not cost the following on-time field.
    for (uint64_t i = 1; i <= 600; ++i) {
        const auto arrival = i * tick + (i % 2 ? 1000000 : 0);
        assert(pacer.due(arrival, options, kDisplayMhz));
        assert(!pacer.due(arrival, options, kDisplayMhz));
    }

    // A cap between 30 and 60 Hz must not round down to every other field.
    options.frame_limit = 45;
    int shown = 0;
    for (uint64_t i = 0; i < 600; ++i)
        shown += pacer.due((601 + i) * tick, options, kDisplayMhz);
    assert(shown >= 449 && shown <= 451);

    constexpr uint64_t resume = 3000 * tick;
    assert(pacer.due(resume, options, kDisplayMhz));
    assert(!pacer.due(resume + 1, options, kDisplayMhz));
    options.frame_limit = kFrameLimitUnlimited;
    assert(pacer.due(resume + 2, options, kDisplayMhz));
    options.frame_limit = 45;
    assert(pacer.due(resume + 3, options, kDisplayMhz));

    // Arbitrary rates need no table. Fields at 984 Hz held to 37 Hz show about 37 in one second.
    {
        dfs::renderer::FramePacer odd;
        TsOptions fast;
        fast.frame_limit = 37;
        constexpr uint64_t field = 1000000000ull / 984;
        int shown_odd = 0;
        for (uint64_t i = 0; i < 984; ++i)
            shown_odd += odd.due(i * field, fast, kDisplayMhz);
        assert(shown_odd >= 35 && shown_odd <= 39);
        // A cap of 984 Hz on fields arriving at 37 Hz shows every one.
        fast.frame_limit = 984;
        dfs::renderer::FramePacer all;
        constexpr uint64_t slow = 1000000000ull / 37;
        int shown_all = 0;
        for (uint64_t i = 0; i < 37; ++i)
            shown_all += all.due(i * slow, fast, kDisplayMhz);
        assert(shown_all == 37);
    }

    // A value outside the range gives no cap and never divides by zero.
    options.frame_limit = -60;
    assert(pacer.due(resume + 4, options, kDisplayMhz));
    assert(pacer.due(resume + 5, options, kDisplayMhz));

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
