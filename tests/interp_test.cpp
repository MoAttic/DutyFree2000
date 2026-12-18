// SPDX-License-Identifier: GPL-3.0-or-later
// The tick grid, the tick alpha and the state interpolation that presentation above the tick rate stands on.
#include "sys/sys_interp.h"
#include "sys/sys_time.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <initializer_list>

using namespace dfs::sys;

static bool near(float a, float b, float eps = 1e-5f) { return std::fabs(a - b) <= eps; }

static Pose pose(float x, float y, float z, float angle = 0.0f) {
    Pose p;
    p.pos[0] = x;
    p.pos[1] = y;
    p.pos[2] = z;
    p.rot[0] = 0;
    p.rot[1] = std::sin(angle * 0.5f);
    p.rot[2] = 0;
    p.rot[3] = std::cos(angle * 0.5f);
    return p;
}

static void tick_grid() {
    // NTSC is exactly 60000/1001 Hz: 60000 ticks last 1001 seconds, with no drift from a rounded period.
    assert(tick_start_ns(0, false) == 0);
    assert(tick_start_ns(60000, false) == 1001ull * 1000000000ull);
    assert(tick_start_ns(6000000, false) == 100100ull * 1000000000ull);
    // PAL is 50 Hz.
    assert(tick_start_ns(50, true) == 1000000000ull);
    assert(tick_start_ns(3, true) == 3 * kPalFieldNs);
    // The grid is monotonic and a tick is never shorter or longer than one rounding unit of the period.
    for (uint64_t t = 0; t < 5000; ++t) {
        const uint64_t len = tick_start_ns(t + 1, false) - tick_start_ns(t, false);
        assert(len == 16683333 || len == 16683334);
    }
    // tick_at inverts tick_start at and just before each start.
    for (bool pal : {false, true}) {
        for (uint64_t t = 1; t < 5000; t += 7) {
            assert(tick_at(tick_start_ns(t, pal), pal) == t);
            assert(tick_at(tick_start_ns(t, pal) - 1, pal) == t - 1);
        }
    }
    // A long run keeps the rate: one hour of host time holds 215784 whole ticks.
    assert(tick_at(3600ull * 1000000000ull, false) == 215784);
    assert(tick_at(3600ull * 1000000000ull, true) == 180000);
}

static void alpha() {
    for (bool pal : {false, true}) {
        // Zero at a tick start, half way near the middle, never outside [0, 1].
        assert(tick_alpha(tick_start_ns(10, pal), pal) == 0.0);
        const uint64_t mid = (tick_start_ns(10, pal) + tick_start_ns(11, pal)) / 2;
        assert(std::fabs(tick_alpha(mid, pal) - 0.5) < 1e-6);
        // Across four ticks the alpha stays in range and only falls back at a tick start.
        double previous = 0.0;
        int falls = 0;
        for (uint64_t t = 0; t < 4 * (pal ? kPalFieldNs : kNtscFieldNs); t += 100000) {
            const double a = tick_alpha(t, pal);
            assert(a >= 0.0 && a <= 1.0);
            falls += a < previous;
            previous = a;
        }
        assert(falls == 3);
    }
    assert(alpha_within(100, 100, 1000) == 0.0);
    assert(alpha_within(600, 100, 1000) == 0.5);
    assert(alpha_within(1100, 100, 1000) == 1.0);
    assert(alpha_within(5000, 100, 1000) == 1.0);
    assert(alpha_within(50, 100, 1000) == 0.0);
    assert(alpha_within(50, 100, 0) == 1.0);
}

static void interpolation() {
    assert(clamp_alpha(-1.0f) == 0.0f && clamp_alpha(2.0f) == 1.0f && clamp_alpha(0.25f) == 0.25f);
    assert(clamp_alpha(std::nanf("")) == 1.0f);
    const Pose a = pose(0, 10, 0), b = pose(4, 10, -8, 1.0f);
    // The ends are the two states.
    Pose at0 = interpolate(a, b, 0.0f), at1 = interpolate(a, b, 1.0f);
    for (int i = 0; i < 3; ++i) assert(near(at0.pos[i], a.pos[i]) && near(at1.pos[i], b.pos[i]));
    for (int i = 0; i < 4; ++i) assert(near(at0.rot[i], a.rot[i]) && near(at1.rot[i], b.rot[i]));
    // The middle is half way, and the rotation stays a unit quaternion.
    Pose mid = interpolate(a, b, 0.5f);
    assert(near(mid.pos[0], 2) && near(mid.pos[1], 10) && near(mid.pos[2], -4));
    float length = 0;
    for (float q : mid.rot) length += q * q;
    assert(near(length, 1.0f));
    assert(near(mid.rot[1], std::sin(0.25f), 1e-3f));
    // An alpha outside [0, 1] never extrapolates.
    assert(near(interpolate(a, b, 3.0f).pos[0], 4) && near(interpolate(a, b, -3.0f).pos[0], 0));
    // The shorter arc: a quaternion and its negation are one rotation, and the blend does not spin the long way.
    Pose flipped = b;
    for (float &q : flipped.rot) q = -q;
    Pose via = interpolate(a, flipped, 0.5f);
    assert(near(via.rot[1], mid.rot[1], 1e-5f) && near(via.rot[3], mid.rot[3], 1e-5f));
    // A zero quaternion falls back to the current rotation.
    Pose broken = a;
    for (float &q : broken.rot) q = 0;
    Pose zero = b;
    for (float &q : zero.rot) q = 0;
    assert(near(interpolate(broken, zero, 0.5f).rot[3], 0.0f));

    // Angles take the short way around.
    constexpr float kPi = 3.14159265f;
    assert(near(lerp_angle(0.0f, 1.0f, 0.5f), 0.5f));
    assert(near(lerp_angle(kPi - 0.1f, -kPi + 0.1f, 0.5f), kPi, 1e-4f) ||
           near(lerp_angle(kPi - 0.1f, -kPi + 0.1f, 0.5f), -kPi, 1e-4f));
    assert(near(lerp_angle(-3.0f, 3.0f, 0.0f), -3.0f) && near(lerp_angle(0.1f, 6.2831853f - 0.1f, 1.0f), -0.1f, 1e-4f));
    assert(near(interpolate_scalar(60, 90, 0.5f), 75) && interpolate_scalar(60, 90, 0.5f, true) == 90);
}

static void teleport() {
    const Pose a = pose(0, 0, 0), near_b = pose(10, 0, 0), far_b = pose(5000, 0, 0);
    assert(!teleported(a, near_b, false));
    assert(teleported(a, far_b, false));
    assert(teleported(a, near_b, true));
    // A step at the limit still blends, one past it snaps.
    assert(!teleported(a, pose(kTeleportDistance, 0, 0), false));
    assert(teleported(a, pose(kTeleportDistance + 1, 0, 0), false));
    // A diagonal step counts its whole length.
    assert(teleported(a, pose(800, 800, 0), false));
    // Snapping draws the current pose at every alpha, so nothing streaks across the map.
    for (float t : {0.0f, 0.3f, 0.99f, 1.0f}) {
        assert(interpolate(a, far_b, t).pos[0] == 5000);
        assert(interpolate(a, near_b, t, true).pos[0] == 10);
    }
    // Not a number is a teleport too, so a bad value cannot reach the screen as a blend.
    Pose nan = a;
    nan.pos[0] = std::nanf("");
    assert(teleported(a, nan, false));
}

static void unlocked_pacing() {
    // The rate between ticks: off without Unlock, the cap above 60 Hz, a default otherwise.
    assert(unlocked_present_hz(false, 2, 0) == 0 && unlocked_present_hz(false, 1, 240) == 0);
    assert(unlocked_present_hz(true, 0, 0) == kUnlockedHz && unlocked_present_hz(true, 2, 0) == kUnlockedHz);
    assert(unlocked_present_hz(true, 1, 240) == 240 && unlocked_present_hz(true, 1, 5000) == kUnlockedMaxHz);
    assert(unlocked_present_hz(true, 1, 60) == 0 && unlocked_present_hz(true, 1, 30) == 0);
    assert(unlocked_present_hz(true, 1, 0) == kUnlockedHz);
    // Unlock lifts the gameplay cap.
    assert(frame_policy(int(CapPolicy::Fixed), 30, 1, true).cap_hz == 0);
    assert(frame_policy(int(CapPolicy::Fixed), 30, 1, false).cap_hz == 30);

    // One tick on a fake clock: the presents land one period apart, end before the guard, and never pass the tick.
    for (int hz : {75, 120, 144, 240}) {
        for (bool pal : {false, true}) {
            const uint64_t tick = pal ? kPalFieldNs : kNtscFieldNs, start = 1000000000;
            const uint64_t period = 1000000000ull / hz, guard = 500000;
            uint64_t last = start;
            int extra = 0;
            while (uint64_t next = next_extra_present_ns(start, tick, last, hz, guard)) {
                assert(next == last + period && next + guard < start + tick);
                last = next;
                ++extra;
            }
            // The tick holds as many extra presents as fit before the guard, so 144 Hz gives an NTSC tick two.
            const int expected = int((tick - guard - 1) / period);
            assert(extra == expected);
        }
    }
    // Presenting above 60 Hz really happens: 144 Hz gives at least two presents in every NTSC tick.
    uint64_t last = 0;
    int shown = 1;
    while (uint64_t next = next_extra_present_ns(0, kNtscFieldNs, last, 144, 500000)) {
        last = next;
        ++shown;
    }
    assert(shown >= 2);
    // No rate, no tick, or no room: nothing more to present.
    assert(next_extra_present_ns(0, kNtscFieldNs, 0, 0, 0) == 0);
    assert(next_extra_present_ns(0, 0, 0, 144, 0) == 0);
    assert(next_extra_present_ns(0, kNtscFieldNs, kNtscFieldNs - 1000, 144, 500000) == 0);
    assert(next_extra_present_ns(0, 400000, 0, 144, 500000) == 0);
    // A late present is measured from itself, a present from before the tick from the tick start.
    assert(next_extra_present_ns(1000, kNtscFieldNs, 5000000, 144, 0) == 5000000 + 1000000000ull / 144);
    assert(next_extra_present_ns(10000000, kNtscFieldNs, 0, 144, 0) == 10000000 + 1000000000ull / 144);
}

int main() {
    tick_grid();
    alpha();
    interpolation();
    teleport();
    unlocked_pacing();
    std::puts("interp ok");
}
