// SPDX-License-Identifier: GPL-3.0-or-later
// Widescreen, field of view and frame rate unlock are accepted on every host, and unlock decouples
// presentation from the simulation tick.
#include "dfs_check.h"
#include "renderer/r_public.h"
#include "sys/sys_interp.h"
#include "sys/sys_public.h"
#include "sys/sys_time.h"
#include "ui/ui_options.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <utility>

using namespace dfs;

static const OptionsField &field(int TsOptions::*member) {
    for (const auto &f : options_fields())
        if (f.member == member)
            return f;
    assert(false);
    return options_fields().front();
}

static void acceptance() {
    const TsOptions base;
    for (bool native : {false, true}) {
        for (int version : {0, 1, 2}) {
            // Each of the three options changes alone to every value the menu offers, with no
            // error.
            for (auto member : {&TsOptions::widescreen, &TsOptions::fov, &TsOptions::unlock}) {
                const auto &f = field(member);
                for (int value = f.min; value <= f.max; value += f.step ? f.step : 1) {
                    TsOptions next = base;
                    next.*member = value;
                    assert(renderer::unavailable_option(next, base, version, native).empty());
                    // And back again.
                    assert(renderer::unavailable_option(base, next, version, native).empty());
                }
            }
            // All three at once, as the menu applies a staged change.
            TsOptions all = base;
            all.widescreen = 1;
            all.fov = 95;
            all.unlock = 1;
            assert(renderer::unavailable_option(all, base, version, native).empty());
            // An option the host cannot apply still names itself.
            TsOptions bad = base;
            bad.msaa = 4;
            assert(renderer::unavailable_option(bad, base, version, native) ==
                   std::string(field(&TsOptions::msaa).label) + " is unavailable");
            // An unchanged option never errors.
            assert(renderer::unavailable_option(base, base, version, native).empty());
        }
    }
    // The range of the field of view row allows zero for the original and up to 110.
    const auto &fov = field(&TsOptions::fov);
    assert(fov.min == 0 && fov.max == 110 && fov.initial == 0);
}

static void view_request() {
    TsOptions options;
    auto request = renderer::view_request({1920, 1080}, options);
    assert(request.aspect_scale == 1.0f && request.fov == 0);
    options.widescreen = 1;
    options.fov = 90;
    request = renderer::view_request({1920, 1080}, options);
    assert(request.aspect_scale > 1.33f && request.aspect_scale < 1.34f && request.fov == 90);
    // Ultrawide widens more, and the output keeps its shape from 4 by 3 up to 32 by 9.
    const auto ultra = renderer::view_request({3440, 1440}, options);
    assert(ultra.aspect_scale > 1.79f && ultra.aspect_scale < 1.80f);
    assert(renderer::view_request({5120, 1440}, options).aspect_scale > 2.6f);
    // A narrow window letterboxes to 16 by 9 and gets the 16 by 9 widening.
    assert(renderer::view_request({800, 600}, options).aspect_scale == request.aspect_scale);
    options.fov = -10;
    assert(renderer::view_request({1920, 1080}, options).fov == 0);
}

static void pacing() {
    TsOptions options;
    constexpr uint64_t tick = sys::kNtscFieldNs;
    // Locked, a fixed cap of 30 shows every other field. Unlock shows every field.
    options.cap_policy = 1;
    options.cap_hz = 30;
    renderer::FramePacer locked, unlocked;
    int locked_shown = 0, unlocked_shown = 0;
    for (uint64_t i = 0; i < 600; ++i) {
        locked_shown += locked.due(i * tick, options);
        TsOptions open = options;
        open.unlock = 1;
        unlocked_shown += unlocked.due(i * tick, open);
    }
    assert(locked_shown >= 297 && locked_shown <= 303);
    assert(unlocked_shown == 600);

    // Unlocked, the host presents above 60 Hz between ticks and the tick itself stays on its grid.
    options.unlock = 1;
    options.cap_policy = 0;
    const int hz = sys::unlocked_present_hz(options.unlock, options.cap_policy, options.cap_hz);
    assert(hz == sys::kUnlockedMaxHz);
    assert(sys::unlocked_present_hz(true, int(sys::CapPolicy::Max), options.cap_hz) == 2000);
    for (bool pal : {false, true}) {
        const uint64_t length = pal ? sys::kPalFieldNs : sys::kNtscFieldNs;
        uint64_t total = 0;
        for (uint64_t t = 0; t < 600; ++t) {
            const uint64_t start = sys::tick_start_ns(t, pal);
            uint64_t last = start;
            int presents = 1;
            while (uint64_t next = sys::next_extra_present_ns(start, length, last, hz, 500000)) {
                assert(next > last && next < start + length);
                last = next;
                ++presents;
            }
            total += presents;
        }
        // Per second of game time: more than 60 presents on NTSC and more than 50 on PAL, and ticks
        // unchanged.
        assert(total > 600u * 2);
        assert(sys::tick_start_ns(600, pal) == (pal ? 600ull * 20000000 : 600ull * 50050000 / 3));
    }
    // Locked, there is nothing extra to present.
    options.unlock = 0;
    assert(sys::unlocked_present_hz(options.unlock, options.cap_policy, options.cap_hz) == 0);
    assert(renderer::interpolation_alpha() == 1.0);
    // The native renderer reads the camera view at that alpha: the current tick when idle, none
    // before a tick.
    float view[16];
    sys::live_camera().reset();
    assert(!renderer::interpolated_view(view));
    float first[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    float second[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -4, 0, 0, 1};
    sys::live_camera().capture(first);
    sys::live_camera().tick();
    sys::live_camera().capture(second);
    sys::live_camera().tick();
    assert(renderer::interpolated_view(view) && view[12] == -4.0f);
    sys::live_camera().reset();
}

// Arbitrary rates and output sizes go through the same arithmetic as the stock ones.
static void odd_rates_and_sizes() {
    const int fixed = static_cast<int>(sys::CapPolicy::Fixed);
    // A fixed cap above 60 Hz is honoured to the ceiling. One at or under 60 Hz shows a picture per
    // tick.
    assert(sys::unlocked_present_hz(true, fixed, 984) == 984);
    assert(sys::unlocked_present_hz(true, fixed, 37) == 0);
    assert(sys::unlocked_present_hz(true, fixed, 20000) == sys::kUnlockedMaxHz);
    assert(sys::unlocked_present_hz(false, fixed, 984) == 0);
    // The extra presents of one tick at 984 Hz stay inside the tick and keep their guard.
    constexpr uint64_t kTickNs = 1000000000ull / 37, kGuardNs = 500000;
    uint64_t last = 0;
    int presents = 1;
    while (uint64_t next = sys::next_extra_present_ns(0, kTickNs, last, 984, kGuardNs)) {
        assert(next > last && next < kTickNs);
        last = next;
        ++presents;
    }
    assert(presents > 10 && presents <= 984 / 37 + 2);
    // A view of any shape is accepted with no error, widescreen included.
    TsOptions wide;
    wide.widescreen = 1;
    for (auto [w, h] : {std::pair{20000, 10984}, std::pair{1337, 777}, std::pair{419, 1999}}) {
        const float scale = sys::view_aspect_scale({w, h}, true);
        assert(scale >= 1.0f && scale <= 32.0f / 9.0f * 0.75f + 1e-3f);
        assert(renderer::unavailable_option(wide, TsOptions{}, 2, true).empty());
    }
}

static int test_main() {
    odd_rates_and_sizes();
    acceptance();
    view_request();
    pacing();
    std::puts("unlock ok");
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
