// SPDX-License-Identifier: GPL-3.0-or-later
// The tick grid, the tick alpha and the state interpolation that presentation above the tick rate
// stands on.
#include "dfs_check.h"
#include "sys/sys_interp.h"
#include "sys/sys_time.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <initializer_list>

using namespace dfs::sys;

static bool near(float a, float b, float eps = 1e-5f) {
    return std::fabs(a - b) <= eps;
}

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
    // NTSC is exactly 60000/1001 Hz: 60000 ticks last 1001 seconds, with no drift from a rounded
    // period.
    assert(tick_start_ns(0, false) == 0);
    assert(tick_start_ns(60000, false) == 1001ull * 1000000000ull);
    assert(tick_start_ns(6000000, false) == 100100ull * 1000000000ull);
    // PAL is 50 Hz.
    assert(tick_start_ns(50, true) == 1000000000ull);
    assert(tick_start_ns(3, true) == 3 * kPalFieldNs);
    // The grid is monotonic and a tick is never shorter or longer than one rounding unit of the
    // period.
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
    for (int i = 0; i < 3; ++i)
        assert(near(at0.pos[i], a.pos[i]) && near(at1.pos[i], b.pos[i]));
    for (int i = 0; i < 4; ++i)
        assert(near(at0.rot[i], a.rot[i]) && near(at1.rot[i], b.rot[i]));
    // The middle is half way, and the rotation stays a unit quaternion.
    Pose mid = interpolate(a, b, 0.5f);
    assert(near(mid.pos[0], 2) && near(mid.pos[1], 10) && near(mid.pos[2], -4));
    float length = 0;
    for (float q : mid.rot)
        length += q * q;
    assert(near(length, 1.0f));
    assert(near(mid.rot[1], std::sin(0.25f), 1e-3f));
    // An alpha outside [0, 1] never extrapolates.
    assert(near(interpolate(a, b, 3.0f).pos[0], 4) && near(interpolate(a, b, -3.0f).pos[0], 0));
    // The shorter arc: a quaternion and its negation are one rotation, and the blend does not spin
    // the long way.
    Pose flipped = b;
    for (float &q : flipped.rot)
        q = -q;
    Pose via = interpolate(a, flipped, 0.5f);
    assert(near(via.rot[1], mid.rot[1], 1e-5f) && near(via.rot[3], mid.rot[3], 1e-5f));
    // A zero quaternion falls back to the current rotation.
    Pose broken = a;
    for (float &q : broken.rot)
        q = 0;
    Pose zero = b;
    for (float &q : zero.rot)
        q = 0;
    assert(near(interpolate(broken, zero, 0.5f).rot[3], 0.0f));

    // Angles take the short way around.
    constexpr float kPi = 3.14159265f;
    assert(near(lerp_angle(0.0f, 1.0f, 0.5f), 0.5f));
    assert(near(lerp_angle(kPi - 0.1f, -kPi + 0.1f, 0.5f), kPi, 1e-4f) ||
           near(lerp_angle(kPi - 0.1f, -kPi + 0.1f, 0.5f), -kPi, 1e-4f));
    assert(near(lerp_angle(-3.0f, 3.0f, 0.0f), -3.0f) &&
           near(lerp_angle(0.1f, 6.2831853f - 0.1f, 1.0f), -0.1f, 1e-4f));
    assert(near(interpolate_scalar(60, 90, 0.5f), 75) &&
           interpolate_scalar(60, 90, 0.5f, true) == 90);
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
    // Auto and Max aim at the 2000 Hz limit, well above 144 Hz.
    assert(unlocked_present_hz(true, 0, 0) == 2000 && unlocked_present_hz(true, 2, 0) == 2000);
    assert(unlocked_present_hz(true, 1, 240) == 240 &&
           unlocked_present_hz(true, 1, 5000) == kUnlockedMaxHz);
    assert(unlocked_present_hz(true, 1, 60) == 0 && unlocked_present_hz(true, 1, 30) == 0);
    assert(unlocked_present_hz(true, 1, 0) == kUnlockedMaxHz);
    // Unlock lifts the gameplay cap.
    assert(frame_policy(int(CapPolicy::Fixed), 30, 1, true).cap_hz == 0);
    assert(frame_policy(int(CapPolicy::Fixed), 30, 1, false).cap_hz == 30);

    // One tick on a fake clock: the presents land one period apart, end before the guard, and never
    // pass the tick.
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
            // The tick holds as many extra presents as fit before the guard, so 144 Hz gives an
            // NTSC tick two.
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
    assert(next_extra_present_ns(1000, kNtscFieldNs, 5000000, 144, 0) ==
           5000000 + 1000000000ull / 144);
    assert(next_extra_present_ns(10000000, kNtscFieldNs, 0, 144, 0) ==
           10000000 + 1000000000ull / 144);
}

// A view matrix as the guest look at writes it, for an eye and a yaw about the up axis.
static void look(float *m, float x, float y, float z, float yaw) {
    const float c = std::cos(yaw), s = std::sin(yaw);
    const float r[3][3] = {{c, 0, s}, {0, 1, 0}, {-s, 0, c}};
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col)
            m[row * 4 + col] = r[row][col];
        m[row * 4 + 3] = 0;
    }
    for (int col = 0; col < 3; ++col)
        m[12 + col] = -(x * r[0][col] + y * r[1][col] + z * r[2][col]);
    m[15] = 1;
}

static void live_camera_track() {
    float a[16], b[16], out[16];
    // The view survives the trip through a pose, for every quaternion branch.
    for (float yaw : {0.0f, 0.7f, 2.0f, 3.0f, -2.5f}) {
        look(a, 10, 20, -30, yaw);
        view_from_pose(pose_from_view(a), out);
        for (int i = 0; i < 16; ++i)
            assert(near(out[i], a[i], 1e-3f));
    }
    const float axes[3][9] = {{1, 0, 0, 0, -1, 0, 0, 0, -1},
                              {-1, 0, 0, 0, 1, 0, 0, 0, -1},
                              {-1, 0, 0, 0, -1, 0, 0, 0, 1}};
    for (const auto &r : axes) {
        float flip[16] = {r[0], r[1], r[2], 0, r[3], r[4], r[5], 0,
                          r[6], r[7], r[8], 0, 0,    0,    0,    1};
        view_from_pose(pose_from_view(flip), out);
        for (int i = 0; i < 16; ++i)
            assert(near(out[i], flip[i], 1e-5f));
    }

    LiveCamera camera;
    assert(!camera.view_at(0.5f, out));
    // The first tick has nothing to blend from, so every alpha shows it.
    look(a, 0, 0, 0, 0.0f);
    camera.capture(a);
    camera.tick();
    assert(camera.view_at(0.0f, out) && near(out[12], 0, 1e-4f));
    assert(camera.view_at(1.0f, out) && near(out[15], 1));
    // A tick moves the eye 10 units and turns it 0.4 radians. Presenting across unlocked frames
    // walks between them.
    look(b, 10, 0, 0, 0.4f);
    camera.capture(b);
    camera.tick();
    Pose pose;
    float last_x = -1.0f;
    for (int frame = 0; frame <= 8; ++frame) {
        const float alpha = frame / 8.0f;
        assert(camera.pose_at(alpha, pose));
        assert(near(pose.pos[0], 10.0f * alpha, 1e-3f));
        assert(pose.pos[0] >= last_x);
        last_x = pose.pos[0];
        // The rotation is the shorter blend and stays unit length.
        assert(near(pose.rot[0] * pose.rot[0] + pose.rot[1] * pose.rot[1] +
                        pose.rot[2] * pose.rot[2] + pose.rot[3] * pose.rot[3],
                    1.0f, 1e-4f));
        assert(camera.view_at(alpha, out));
        float expected[16];
        look(expected, 10.0f * alpha, 0, 0, 0.4f * alpha);
        for (int i = 0; i < 16; ++i)
            assert(near(out[i], expected[i], 2e-2f));
    }
    assert(camera.view_at(0.0f, out));
    for (int i = 0; i < 16; ++i)
        assert(near(out[i], a[i], 1e-4f));
    assert(camera.view_at(1.0f, out));
    for (int i = 0; i < 16; ++i)
        assert(near(out[i], b[i], 1e-4f));
    // A second commit with no new look at never advances the track.
    camera.tick();
    assert(camera.view_at(0.0f, out));
    for (int i = 0; i < 16; ++i)
        assert(near(out[i], a[i], 1e-4f));
    // The next tick moves previous to current.
    look(a, 15, 0, 0, 0.6f);
    camera.capture(a);
    camera.tick();
    assert(camera.pose_at(0.0f, pose) && near(pose.pos[0], 10.0f, 1e-3f));
    assert(camera.pose_at(0.5f, pose) && near(pose.pos[0], 12.5f, 1e-3f));
    // A look at that did not become a tick is not shown yet.
    look(b, 1100, 0, 0, 0.0f);
    camera.capture(b);
    assert(camera.pose_at(1.0f, pose) && near(pose.pos[0], 15.0f, 1e-3f));
    // A step past the teleport distance snaps to the new pose at every alpha.
    camera.tick();
    for (float alpha : {0.0f, 0.5f, 1.0f})
        assert(camera.pose_at(alpha, pose) && near(pose.pos[0], 1100.0f, 1e-2f));
    look(a, 1105, 0, 0, 0.0f);
    camera.capture(a);
    camera.tick();
    assert(camera.pose_at(0.5f, pose) && near(pose.pos[0], 1102.5f, 1e-2f));
    // A cut flag from the game snaps a short step too.
    look(b, 1106, 0, 0, 0.0f);
    camera.capture(b);
    camera.tick(true);
    assert(camera.pose_at(0.0f, pose) && near(pose.pos[0], 1106.0f, 1e-3f));
    // A bad alpha is held to the ends. After a reset there is no view.
    look(a, 1107, 0, 0, 0.0f);
    camera.capture(a);
    camera.tick();
    assert(camera.pose_at(7.0f, pose) && near(pose.pos[0], 1107.0f, 1e-3f));
    assert(camera.pose_at(-3.0f, pose) && near(pose.pos[0], 1106.0f, 1e-3f));
    camera.reset();
    assert(!camera.view_at(0.5f, out));
    // The process wide camera is one object.
    assert(&live_camera() == &live_camera());
}

// Rates the game never used run on the same grid: one second holds exactly that many ticks, no
// tick is off by more than a rounding unit, and the clock delivers every one of them.
static void odd_tick_rates() {
    constexpr uint64_t kSecondNs = 1000000000ull;
    for (uint64_t hz : {984ull, 37ull}) {
        const TickRate rate{hz, kSecondNs};
        assert(tick_start_ns(hz, rate) == kSecondNs &&
               tick_start_ns(hz * 3600, rate) == 3600 * kSecondNs);
        const uint64_t period = kSecondNs / hz;
        for (uint64_t t = 0; t < 2000; ++t) {
            const uint64_t start = tick_start_ns(t, rate);
            const uint64_t len = tick_start_ns(t + 1, rate) - start;
            assert(len == period || len == period + 1);
            assert(tick_at(start, rate) == t);
            if (t > 0)
                assert(tick_at(start - 1, rate) == t - 1);
            // Half way through the tick the alpha sits near one half.
            const double half = alpha_within(start + len / 2, start, len);
            assert(half > 0.49 && half < 0.51);
        }
        TickClock clock(rate, 4);
        clock.advance(0);
        for (uint64_t t = 1; t <= hz; ++t)
            assert(clock.advance(tick_start_ns(t, rate)) == 1);
        assert(clock.delivered() == hz && clock.dropped() == 0);
    }
}

static int test_main() {
    live_camera_track();
    tick_grid();
    odd_tick_rates();
    alpha();
    interpolation();
    teleport();
    unlocked_pacing();
    std::puts("interp ok");
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
