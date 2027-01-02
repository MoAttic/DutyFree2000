// SPDX-License-Identifier: GPL-3.0-or-later
// The Frame Limit on a fake clock and a fake display: Auto holds the refresh of the display, a
// numeric cap is honoured at any rate and Unlimited presents back to back.
// Widescreen, field of view and the Frame Limit are accepted on every host.
#include "dfs_check.h"
#include "renderer/r_public.h"
#include "sys/sys_display_modes.h"
#include "sys/sys_interp.h"
#include "sys/sys_public.h"
#include "sys/sys_time.h"
#include "ui/ui_options.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

using namespace dfs;

namespace {
/** The fields of one run, ten seconds of NTSC. */
constexpr uint64_t kTicks = 600;
/** The time the host leaves clear of the next tick. */
constexpr uint64_t kGuardNs = 500000;
/** Extra presents of one NTSC tick at 2000 Hz, and the field itself. */
constexpr size_t kPerTickAtCeiling = 33;
/** The displays of the cases, in millihertz. */
constexpr uint32_t k60 = 60000, k144 = 144000;

/** The pictures one run puts on screen: each field the cap admits and each extra present that fits
 *  its tick, as the host loop schedules them. */
struct Shown {
    size_t count = 0;
    uint64_t shortest_gap = UINT64_MAX;
};

/** Runs ten seconds of fields under the options on a display. */
Shown run(const TsOptions &options, uint32_t display_mhz, bool pal = false) {
    renderer::FramePacer pacer;
    Shown shown;
    uint64_t previous = 0;
    const auto put = [&](uint64_t at) {
        if (shown.count++ != 0) {
            shown.shortest_gap = std::min(shown.shortest_gap, at - previous);
        }
        previous = at;
    };
    const auto cap = renderer::frame_cap_mhz(options, display_mhz);
    for (uint64_t tick = 0; tick < kTicks; ++tick) {
        const uint64_t start = motech_tick_rate_time_ns(sys::tick_rate(pal), tick);
        const uint64_t length = motech_tick_rate_time_ns(sys::tick_rate(pal), tick + 1) - start;
        if (!pacer.due(start, options, display_mhz)) {
            continue;
        }
        put(start);
        uint64_t last = start;
        while (const uint64_t next =
                   sys::next_extra_present_ns(start, length, last, cap.value_or(0), kGuardNs)) {
            put(next);
            last = next;
        }
    }
    return shown;
}

/** Options with one Frame Limit and one Sync mode. */
TsOptions limited(int frame_limit, MoTechSyncMode sync = MOTECH_SYNC_OFF) {
    TsOptions options;
    options.frame_limit = frame_limit;
    options.sync = sync;
    return options;
}

/** The cap of some options on a display, zero when there is none. */
uint32_t cap_of(const TsOptions &options, uint32_t display_mhz) {
    return renderer::frame_cap_mhz(options, display_mhz).value_or(0);
}

/** Auto follows the display, and no picture comes sooner than one refresh after the last. */
void auto_display_cap() {
    const TsOptions options = limited(kFrameLimitAuto);
    CHECK(cap_of(options, k60) == k60);
    CHECK(cap_of(options, 143998) == 143998);
    CHECK(cap_of(limited(kFrameLimitAuto, MOTECH_SYNC_VSYNC), k60) == k60);
    CHECK(cap_of(limited(kFrameLimitAuto, MOTECH_SYNC_VRR), k60) == 57000);
    CHECK(cap_of(options, 5000000) == 5000000);
    CHECK(!renderer::frame_cap_mhz(options, 0));
    for (const bool pal : {false, true}) {
        const Shown at60 = run(options, k60, pal);
        CHECK(at60.count == kTicks);
    }
    const Shown at144 = run(options, k144);
    CHECK(at144.count == 2 * kTicks);
    CHECK(at144.shortest_gap >= sys::cap_period_ns(k144));
    const Shown vrr = run(limited(kFrameLimitAuto, MOTECH_SYNC_VRR), k60);
    CHECK(vrr.count >= 569 && vrr.count <= 572);
}

/** A numeric cap is that number on every display and in every Sync mode. */
void fixed_at_any_rate() {
    for (const int hz : {30, 60, 144, 240, 984, 2000, 5000}) {
        for (const auto sync : {MOTECH_SYNC_OFF, MOTECH_SYNC_VSYNC, MOTECH_SYNC_VRR}) {
            CHECK(cap_of(limited(hz, sync), k60) == uint32_t(hz) * 1000);
        }
    }
    CHECK(!renderer::frame_cap_mhz(limited(kFrameLimitUnlimited + 1), k60));
    CHECK(!renderer::frame_cap_mhz(limited(-1), k60));
    const Shown top = run(limited(2000), k60);
    CHECK(top.count == kPerTickAtCeiling * kTicks);
    CHECK(top.shortest_gap >= sys::cap_period_ns(2000000));
    CHECK(run(limited(240), k60).count == 4 * kTicks);
    const size_t half = run(limited(30), k60).count;
    CHECK(half >= 299 && half <= 301);
}

/** The default is Unlimited: no cap on any display, so presents follow each other with no wait. */
void unlimited_by_default() {
    const TsOptions defaults;
    CHECK(defaults.frame_limit == kFrameLimitUnlimited);
    CHECK(renderer::frame_cap_mhz(defaults, k60) == std::optional<uint32_t>(0));
    CHECK(renderer::frame_cap_mhz(defaults, 0) == std::optional<uint32_t>(0));
    constexpr uint64_t kDrawNs = 1000000;
    uint64_t now = 0;
    sys::Cadence cadence;
    const sys::IdleSchedule plan{sys::kNtscFieldNs, 0, sys::kNtscFieldNs, 0, kGuardNs};
    const int shown = sys::present_between(
        plan, cadence,
        [&](uint64_t wake) {
            now = std::max(now, wake);
            return now;
        },
        [&](double) { return now += kDrawNs; });
    CHECK(shown == 17);
}

/** The wake up error of the jitter cases. */
constexpr int64_t kJitterNs = 2000000;
/** The ticks of one jitter case, each with one extra present. */
constexpr uint64_t kJitterTicks = 200;

/** The alphas under a cap that fits one extra present in a tick, whose wake ups come late and early
 *  in turn. */
std::vector<double> jittered_alphas(uint32_t cap_mhz) {
    sys::Cadence cadence;
    std::vector<double> alphas;
    int64_t jitter = kJitterNs;
    for (uint64_t tick = 0; tick < kJitterTicks; ++tick) {
        const uint64_t start = tick * sys::kNtscFieldNs;
        cadence.slot_ns = start;
        (void)sys::present_between(
            {start + sys::kNtscFieldNs, start, sys::kNtscFieldNs, cap_mhz, kGuardNs}, cadence,
            [&](uint64_t wake) {
                jitter = -jitter;
                return uint64_t(int64_t(wake) + jitter);
            },
            [&](double alpha) {
                alphas.push_back(alpha);
                return cadence.slot_ns;
            });
    }
    return alphas;
}

/** The picture clock holds the pictures of an even cap still through 2 ms wake up errors, and takes
 *  the wake ups of an uneven cap as measured. */
void picture_clock_steadies_the_alpha() {
    CHECK(sys::picture_period_ns(sys::kNtscFieldNs, 120000) == sys::cap_period_ns(120000));
    CHECK(sys::picture_period_ns(sys::kPalFieldNs, 100000) == sys::cap_period_ns(100000));
    CHECK(sys::picture_period_ns(sys::kNtscFieldNs, k144) == 0);
    CHECK(sys::picture_period_ns(sys::kNtscFieldNs, 0) == 0);
    CHECK(sys::picture_period_ns(sys::kNtscFieldNs, MOTECH_FRAME_LIMIT_UNCAPPED) == 0);
    const auto even = jittered_alphas(120000);
    CHECK(even.size() == kJitterTicks);
    CHECK(std::all_of(even.begin(), even.end(),
                      [](double alpha) { return alpha > 0.48 && alpha < 0.52; }));
    const auto uneven = jittered_alphas(k144);
    CHECK(uneven.size() == kJitterTicks);
    const double slot = double(sys::cap_period_ns(k144)) / double(sys::kNtscFieldNs);
    const double error = double(kJitterNs) / double(sys::kNtscFieldNs);
    CHECK(std::all_of(uneven.begin(), uneven.end(), [&](double alpha) {
        return std::abs(std::abs(alpha - slot) - error) < 0.001;
    }));
}

/** The menu offers the caps of the monitor, the console rate of the version and Unlimited. */
void stops_follow_the_monitor() {
    const MonitorModes monitor{{{1920, 1080, 144000}}, 144000};
    const std::vector<int> ntsc{kFrameLimitAuto,     36, 48, 60, 72, 144, 288, 432, 576,
                                kFrameLimitUnlimited};
    CHECK(frame_limit_stops(monitor, 0) == ntsc);
    const std::vector<int> pal{kFrameLimitAuto, 50, kFrameLimitUnlimited};
    CHECK(frame_limit_stops({}, kPalBaseVersion) == pal);
    const std::vector<int> sizes{sys::kResolutionAuto, sys::resolution_value({1920, 1080})};
    CHECK(resolution_stops(monitor) == sizes);
}

/** The two MoTech rows are the only pacing settings. */
void one_setting_each() {
    int sync = 0, frame_limit = 0;
    for (const auto &field : options_fields()) {
        sync += std::strcmp(field.key, MOTECH_CVAR_R_SYNC) == 0 ? 1 : 0;
        frame_limit += std::strcmp(field.key, MOTECH_CVAR_R_FRAMELIMIT) == 0 ? 1 : 0;
        for (const char *old : {"unlock", "cap_policy", "cap_hz", "vsync"}) {
            CHECK(std::strcmp(field.key, old) != 0);
        }
    }
    CHECK(sync == 1 && frame_limit == 1);
}

/** The table row of a setting. */
const OptionsField &field(int TsOptions::*member) {
    const auto &fields = options_fields();
    return *std::find_if(fields.begin(), fields.end(),
                         [member](const OptionsField &one) { return one.member == member; });
}

/** Widescreen, field of view and every Frame Limit apply on every host. */
void acceptance() {
    const TsOptions base;
    for (bool native : {false, true}) {
        for (int version : {0, 1, 2}) {
            // Each of the three options changes alone to values the menu offers, with no error.
            for (auto member : {&TsOptions::widescreen, &TsOptions::fov}) {
                const auto &f = field(member);
                for (int value = f.min; value <= f.max; value += f.step) {
                    TsOptions next = base;
                    next.*member = value;
                    CHECK(renderer::unavailable_option(next, base, version, native).empty());
                    CHECK(renderer::unavailable_option(base, next, version, native).empty());
                }
            }
            for (const int stop : frame_limit_stops({{}, k144}, version)) {
                CHECK(renderer::unavailable_option(limited(stop), base, version, native).empty());
            }
            // All three at once, as the menu applies a staged change.
            TsOptions all = base;
            all.widescreen = 1;
            all.fov = 95;
            all.frame_limit = kFrameLimitUnlimited;
            CHECK(renderer::unavailable_option(all, base, version, native).empty());
            // An option the host cannot apply still names itself.
            TsOptions bad = base;
            bad.msaa = 4;
            CHECK(renderer::unavailable_option(bad, base, version, native) ==
                  std::string(field(&TsOptions::msaa).label) + " is unavailable");
            CHECK(renderer::unavailable_option(base, base, version, native).empty());
        }
    }
    // The range of the field of view row allows zero for the original and up to 110.
    const auto &fov = field(&TsOptions::fov);
    CHECK(fov.min == 0 && fov.max == 110 && fov.initial == 0);
    // A view of any shape is accepted with no error, widescreen included.
    TsOptions wide;
    wide.widescreen = 1;
    for (auto [w, h] : {std::pair{20000, 10984}, std::pair{1337, 777}, std::pair{419, 1999}}) {
        const float scale = sys::view_aspect_scale({w, h}, true);
        CHECK(scale >= 1.0f && scale <= 32.0f / 9.0f * 0.75f + 1e-3f);
        CHECK(renderer::unavailable_option(wide, TsOptions{}, 2, true).empty());
    }
}

/** The HUD, body and lighting settings pass on every host. The level in play decides the last. */
void fancy_availability() {
    const TsOptions base;
    for (bool native : {false, true}) {
        for (auto member : {&TsOptions::hud_safe_zone, &TsOptions::crt, &TsOptions::oled_care,
                            &TsOptions::ragdoll, &TsOptions::corpse_fade, &TsOptions::lighting_mode,
                            &TsOptions::shadows}) {
            TsOptions next = base;
            next.*member = base.*member == 0 ? 1 : 0;
            CHECK(renderer::unavailable_option(next, base, 1, native).empty());
        }
    }
}

/** The view follows the shape of the output and the field of view. */
void view_request() {
    TsOptions options;
    CHECK(options.widescreen == 1);
    options.widescreen = 0;
    auto request = renderer::view_request({1920, 1080}, options);
    CHECK(request.aspect_scale == 1.0f && request.fov == 0);
    options.widescreen = 1;
    options.fov = 90;
    request = renderer::view_request({1920, 1080}, options);
    CHECK(request.aspect_scale > 1.33f && request.aspect_scale < 1.34f && request.fov == 90);
    // Ultrawide widens more, and the output keeps its shape from 4 by 3 up to 32 by 9.
    const auto ultra = renderer::view_request({3440, 1440}, options);
    CHECK(ultra.aspect_scale > 1.79f && ultra.aspect_scale < 1.80f);
    CHECK(renderer::view_request({5120, 1440}, options).aspect_scale > 2.6f);
    // A narrow window letterboxes to 16 by 9 and gets the 16 by 9 widening.
    CHECK(renderer::view_request({800, 600}, options).aspect_scale == request.aspect_scale);
    options.fov = -10;
    CHECK(renderer::view_request({1920, 1080}, options).fov == 0);
}

/** The camera tick and the place of the last view that the host turned. */
uint64_t g_turned_tick = 0;
sys::PicturePlace g_turned_at;

/** Half a turn around the up axis, as what the mouse did since the tick. */
void half_turn(uint64_t tick, const sys::PicturePlace &place, float (&view)[sys::kMatrixFloats]) {
    g_turned_tick = tick;
    g_turned_at = place;
    sys::turn_view({-1, 0, 0, 0, 1, 0, 0, 0, -1}, view);
}

/** The native renderer reads the view that follows the tick of a drawing at the alpha of the
 *  present, which is one when idle, and none for a tick the camera does not hold. In a running
 *  level alone the host turns it by the mouse, whether the next view is there or not. */
void interpolated_camera() {
    CHECK(renderer::interpolation_alpha() == 1.0);
    float view[16];
    sys::live_camera().reset();
    CHECK(!renderer::interpolated_view(0, view) && !renderer::interpolated_view(1, view));
    float first[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    float second[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -4, 0, 0, 1};
    sys::live_camera().capture(first);
    sys::live_camera().tick();
    const uint64_t tick = sys::live_camera().newest()->tick;
    sys::live_camera().capture(second);
    sys::live_camera().tick();
    CHECK(renderer::interpolated_view(tick, view) && view[12] == -4.0f && view[0] == 1.0f);
    renderer::Host host{};
    host.late_look = half_turn;
    host.in_gameplay = [] { return false; };
    renderer::configure(host);
    CHECK(renderer::interpolated_view(tick + 1, view) && view[0] == 1.0f);
    host.in_gameplay = [] { return true; };
    renderer::configure(host);
    CHECK(renderer::interpolated_view(tick + 1, view) && view[0] == -1.0f);
    CHECK(g_turned_tick == tick + 1 && g_turned_at.alpha == 1.0 && g_turned_at.share == 1.0);
    {
        const renderer::PictureAlpha placed(sys::PicturePlace{0.0, 0.25});
        CHECK(renderer::interpolated_view(tick, view) && view[0] == -1.0f && view[12] == 0.0f);
        CHECK(g_turned_tick == tick && g_turned_at.alpha == 0.0 && g_turned_at.share == 0.25);
    }
    CHECK(!renderer::interpolated_view(tick + 2, view) && g_turned_tick == tick);
    renderer::configure({});
    sys::live_camera().reset();
}

/** Commits a view turned around the up axis as the next tick of the live camera. */
void commit_view(float yaw) {
    const MoTechPose pose{{}, {0, std::sin(yaw / 2), 0, std::cos(yaw / 2)}};
    float view[16];
    sys::view_from_pose(pose, view);
    sys::live_camera().capture(view);
    sys::live_camera().tick();
}

/** The yaw of the view that a drawing of a tick has in the picture being presented. */
float presented_yaw(uint64_t tick) {
    float view[16];
    CHECK(renderer::interpolated_view(tick, view));
    const MoTechQuat turn = sys::pose_from_view(view).rotation;
    return 2 * std::atan2(turn.y, turn.w);
}

/** A fast turn at four pictures a tick, on the schedule of the host. The picture of a tick shows
 *  the view of that tick, and each extra present reads a view one even step further, over the ticks
 *  too. The reads leave the ticks of the camera as they were. */
void late_pictures_turn_between_ticks() {
    constexpr float kTurn = 0.2f;
    constexpr int kPictures = 4, kTurnTicks = 12;
    constexpr uint32_t kCap = 240000;
    sys::live_camera().reset();
    commit_view(0);
    commit_view(kTurn);
    sys::Cadence cadence;
    float last = -kTurn / kPictures;
    for (int i = 0; i < kTurnTicks; ++i) {
        commit_view(kTurn * float(i + 2));
        const uint64_t newest = sys::live_camera().newest()->tick, held = newest - 2;
        const auto step = [&] {
            const float yaw = presented_yaw(held);
            CHECK(std::abs(yaw - last - kTurn / kPictures) < 2e-3f);
            last = yaw;
        };
        {
            const renderer::PictureAlpha tick_picture(0.0);
            step();
        }
        const uint64_t start = uint64_t(i + 1) * sys::kNtscFieldNs;
        cadence.slot_ns = start;
        uint64_t now = start;
        const sys::IdleSchedule plan{start + sys::kNtscFieldNs, start, sys::kNtscFieldNs, kCap,
                                     kGuardNs};
        const int extra = sys::present_between(
            plan, cadence, [&](uint64_t until) { return now = until; },
            [&](double alpha) {
                const renderer::PictureAlpha placed(alpha);
                CHECK(renderer::interpolation_alpha() == alpha);
                step();
                return now;
            });
        CHECK(extra == kPictures - 1 && renderer::interpolation_alpha() == 1.0);
        CHECK(sys::live_camera().newest()->tick == newest);
        CHECK(std::abs(presented_yaw(held) - kTurn * float(i + 1)) < 1e-3f);
    }
    sys::live_camera().reset();
}
} // namespace

/** Runs every case inside the budget. */
int main() {
    test_begin();
    auto_display_cap();
    fixed_at_any_rate();
    unlimited_by_default();
    picture_clock_steadies_the_alpha();
    stops_follow_the_monitor();
    one_setting_each();
    acceptance();
    fancy_availability();
    view_request();
    interpolated_camera();
    late_pictures_turn_between_ticks();
    std::puts("frame_limit done");
    return test_finish();
}
