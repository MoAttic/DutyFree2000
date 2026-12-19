// SPDX-License-Identifier: GPL-3.0-or-later
#include "renderer/r_public.h"
#include "ui/ui_options.h"
#include <cassert>

int main() {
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
}
