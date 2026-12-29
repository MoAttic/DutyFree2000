// SPDX-License-Identifier: GPL-3.0-or-later
// The tick grid, the tick alpha and the state interpolation that presentation above the tick rate
// stands on.
#include "dfs_check.h"
#include "sys/sys_interp.h"
#include "sys/sys_time.h"
#include <algorithm>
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

static void alpha() {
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

static void extra_present_pacing() {
    // One tick on a fake clock: the presents land one period apart, end before the guard, and never
    // pass the tick.
    for (int hz : {75, 120, 144, 240}) {
        for (bool pal : {false, true}) {
            const uint64_t tick = pal ? kPalFieldNs : kNtscFieldNs, start = 1000000000;
            const uint64_t period = cap_period_ns(uint32_t(hz) * 1000), guard = 500000;
            const uint64_t clear = std::max(guard, period);
            uint64_t last = start;
            int extra = 0;
            while (uint64_t next =
                       next_extra_present_ns(start, tick, last, uint32_t(hz) * 1000, guard)) {
                assert(next == last + period && next + clear < start + tick);
                last = next;
                ++extra;
            }
            // The tick holds the presents that fit one period before the next tick, so the cap
            // holds across ticks.
            const int expected = int((tick - clear - 1) / period);
            assert(extra == expected);
        }
    }
    // Presenting above 60 Hz really happens: 144 Hz gives at least two presents in every NTSC tick.
    uint64_t last = 0;
    int shown = 1;
    while (uint64_t next = next_extra_present_ns(0, kNtscFieldNs, last, 144000, 500000)) {
        last = next;
        ++shown;
    }
    assert(shown == 2);
    // No rate, no tick, or no room: nothing more to present.
    assert(next_extra_present_ns(0, kNtscFieldNs, 0, 0, 0) == 0);
    assert(next_extra_present_ns(0, 0, 0, 144000, 0) == 0);
    assert(next_extra_present_ns(0, kNtscFieldNs, kNtscFieldNs - 1000, 144000, 500000) == 0);
    assert(next_extra_present_ns(0, 400000, 0, 144000, 500000) == 0);
    // A late present is measured from itself, a present from before the tick from the tick start.
    assert(next_extra_present_ns(1000, kNtscFieldNs, 2000000, 144000, 0) ==
           2000000 + cap_period_ns(144000));
    assert(next_extra_present_ns(10000000, kNtscFieldNs, 0, 144000, 0) ==
           10000000 + cap_period_ns(144000));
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

/** Commits a view as the next tick. */
static void commit(LiveCamera &camera, const float *view) {
    camera.capture(view);
    camera.tick();
}

/** The picture on screen is two ticks older than the newest view. A steady turn is cut into even
 *  steps by the presents between the ticks, over the ticks too, at four pictures a tick. */
static void steady_turn_has_even_steps() {
    constexpr float kTurn = 0.1f;
    constexpr int kPictures = 4;
    LiveCamera camera;
    float view[16], last = 0.0f;
    look(view, 0, 0, 0, 0.0f);
    commit(camera, view);
    look(view, 0, 0, 0, kTurn);
    commit(camera, view);
    for (int tick = 2; tick < 12; ++tick) {
        look(view, 0, 0, 0, kTurn * float(tick));
        commit(camera, view);
        const uint64_t shown = camera.newest()->tick - 2;
        for (int picture = 0; picture < kPictures; ++picture) {
            assert(camera.view_from(shown, float(picture) / kPictures, view) == NextView::Known);
            const float yaw = std::fabs(std::atan2(view[2], view[0]));
            assert((tick == 2 && picture == 0) || near(yaw - last, kTurn / kPictures, 1e-4f));
            last = yaw;
        }
    }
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
    assert(!camera.newest() && camera.view_from(0, 0.5f, out) == NextView::Unknown);
    // The first tick has no next view, so every alpha shows it.
    look(a, 0, 0, 0, 0.0f);
    commit(camera, a);
    const uint64_t first = camera.newest()->tick;
    assert(camera.view_from(first, 0.0f, out) == NextView::Pending && near(out[12], 0, 1e-4f));
    assert(camera.view_from(first, 1.0f, out) == NextView::Pending && near(out[15], 1));
    // A tick moves the eye 10 units and turns it 0.4 radians. Presenting across unlocked frames
    // walks from the first view to the second.
    look(b, 10, 0, 0, 0.4f);
    commit(camera, b);
    assert(camera.newest()->tick == first + 1);
    for (int frame = 0; frame <= 8; ++frame) {
        const float alpha = frame / 8.0f;
        assert(camera.view_from(first, alpha, out) == NextView::Known);
        assert(near(pose_from_view(out).pos[0], 10.0f * alpha, 1e-3f));
        float expected[16];
        look(expected, 10.0f * alpha, 0, 0, 0.4f * alpha);
        for (int i = 0; i < 16; ++i)
            assert(near(out[i], expected[i], 2e-2f));
    }
    // A second commit with no new look at never advances the track.
    camera.tick();
    assert(camera.newest()->tick == first + 1);
    // A look at that did not become a tick is not shown yet.
    look(b, 1110, 0, 0, 0.0f);
    camera.capture(b);
    assert(camera.view_from(first + 1, 1.0f, out) == NextView::Pending);
    assert(near(pose_from_view(out).pos[0], 10.0f, 1e-3f));
    // The view before a step past the teleport distance stays, and so does the one before a cut.
    camera.tick();
    look(a, 1115, 0, 0, 0.0f);
    camera.capture(a);
    camera.tick(true);
    for (float alpha : {0.0f, 0.5f, 1.0f}) {
        assert(camera.view_from(first + 1, alpha, out) == NextView::Known);
        assert(near(pose_from_view(out).pos[0], 10.0f, 1e-3f));
        assert(camera.view_from(first + 2, alpha, out) == NextView::Known);
        assert(near(pose_from_view(out).pos[0], 1110.0f, 1e-2f));
    }
    // A bad alpha is held to the ends.
    look(b, 1116, 0, 0, 0.0f);
    commit(camera, b);
    assert(camera.view_from(first + 3, 7.0f, out) == NextView::Known);
    assert(near(pose_from_view(out).pos[0], 1116.0f, 1e-2f));
    assert(camera.view_from(first + 3, -3.0f, out) == NextView::Known);
    assert(near(pose_from_view(out).pos[0], 1115.0f, 1e-2f));
    // Only the last ticks are kept, and a reset forgets them without using a number again.
    for (size_t i = 0; i < kViewHistory; ++i)
        commit(camera, b);
    const uint64_t newest = camera.newest()->tick;
    assert(camera.view_from(newest - kViewHistory, 0.0f, out) == NextView::Unknown);
    assert(camera.view_from(newest - kViewHistory + 1, 0.0f, out) == NextView::Known);
    camera.reset();
    assert(!camera.newest() && camera.view_from(newest, 0.0f, out) == NextView::Unknown);
    commit(camera, a);
    assert(camera.newest()->tick == newest + 1);
    // The process wide camera is one object.
    assert(&live_camera() == &live_camera());
}

// Rates the game never used run on the same grid: one second holds exactly that many ticks, no
// tick is off by more than a rounding unit, and the clock delivers every one of them.
static void odd_tick_rates() {
    constexpr uint64_t kSecondNs = 1000000000ull;
    for (uint64_t hz : {984ull, 37ull}) {
        const MoTechTickRate rate{hz, kSecondNs};
        assert(motech_tick_rate_time_ns(rate, hz) == kSecondNs &&
               motech_tick_rate_time_ns(rate, hz * 3600) == 3600 * kSecondNs);
        const uint64_t period = kSecondNs / hz;
        for (uint64_t t = 0; t < 2000; ++t) {
            const uint64_t start = motech_tick_rate_time_ns(rate, t);
            const uint64_t len = motech_tick_rate_time_ns(rate, t + 1) - start;
            assert(len == period || len == period + 1);
            // Half way through the tick the alpha sits near one half.
            const double half = alpha_within(start + len / 2, start, len);
            assert(half > 0.49 && half < 0.51);
        }
        SimClock clock(rate, 4);
        clock.advance(0);
        for (uint64_t t = 1; t <= hz; ++t)
            assert(clock.advance(motech_tick_rate_time_ns(rate, t)) == 1);
        assert(clock.delivered() == hz);
    }
}

// A view projection carried from the view of a tick to a later view puts every point where building
// it on the later view would have.
static void carried_view_projection() {
    // Row vectors: a perspective with clip w taken from the camera z, which looks back.
    const float projection[16] = {1.2f, 0, 0, 0, 0, 1.6f, 0, 0, 0, 0, -1.0f, -1, 0, 0, -2.0f, 0};
    auto product = [](const float *a, const float *b, float *out) {
        for (int row = 0; row < 4; ++row)
            for (int col = 0; col < 4; ++col)
                out[row * 4 + col] = a[row * 4] * b[col] + a[row * 4 + 1] * b[4 + col] +
                                     a[row * 4 + 2] * b[8 + col] + a[row * 4 + 3] * b[12 + col];
    };
    float tick[16], later[16], tick_full[16], later_full[16], carried[16];
    view_from_pose(pose(3, -2, 7, 0.4f), tick);
    view_from_pose(pose(3.5f, -2, 6, 1.1f), later);
    product(tick, projection, tick_full);
    product(later, projection, later_full);
    carry_view_projection(tick_full, tick, later, carried);
    for (int i = 0; i < 16; ++i)
        assert(near(carried[i], later_full[i], 1e-4f));
    // The same view changes nothing.
    carry_view_projection(tick_full, tick, tick, carried);
    for (int i = 0; i < 16; ++i)
        assert(near(carried[i], tick_full[i], 1e-4f));
}

static int test_main() {
    carried_view_projection();
    live_camera_track();
    steady_turn_has_even_steps();
    odd_tick_rates();
    alpha();
    interpolation();
    teleport();
    extra_present_pacing();
    std::puts("interp ok");
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
