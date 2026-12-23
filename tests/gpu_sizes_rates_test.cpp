// SPDX-License-Identifier: GPL-3.0-or-later
// Dynamic sizes and rates of the GPU path. Every size and every rate here is an input of a case,
// never a constant of the code: odd GS displays, a window far past any GPU limit, a scale change
// in the middle of a run, and caps and unlocked rates that no table lists. The recording fake
// counts lists and shows. The soft device proves the corner pixel of the odd displays.
#include "dfs_check.h"
#include "fakes/fake_gpu.h"
#include "fakes/parity.h"
#include "renderer/r_gs_gpu.h"
#include "renderer/r_public.h"
#include "sys/sys_gpu.h"
#include "sys/sys_gpu_soft.h"
#include "sys/sys_time.h"
#include "ui/ui_options.h"
#include <algorithm>
#include <stdexcept>
#include <string_view>

using namespace dfs;

namespace {
/** A size in pixels that a case feeds in. */
struct SizeCase {
    int w, h;
};
/** The odd sizes: two GS displays inside the address span and one window past any GPU. */
constexpr SizeCase kGsDisplays[] = {{1337, 777}, {419, 1999}};
constexpr SizeCase kHugeWindow = {20000, 10984};
/** The scales of the Render Scale option in percent. */
constexpr int kScales[] = {50, 100, 150, 200};
constexpr int kNativePercent = 100;
constexpr int kDoubledPercent = 200;
/** The GS framebuffer width unit in pixels. */
constexpr int kGsPageWidth = 64;
/** The size limit a typical GPU reports, and one that no case reaches. */
constexpr int kTypicalMaxSide = 16384;
constexpr int kUnlimitedSide = 1 << 20;
/** Ticks of one rate case. */
constexpr uint64_t kTicks = 60;
/** The guest fields of the two video standards, as rates the cap options use. */
constexpr int kNtscCapHz = 60;
constexpr int kPalCapHz = 50;
/** The cap options of the rate matrix: odd ones no table lists, then the declared unlocked ones. */
constexpr int kOddCapBelow = 37;
constexpr int kOddCapAbove = 984;
constexpr int kDeclaredUnlocked[] = {sys::kUnlockedHz, sys::kUnlockedMaxHz};

/** The number of GS framebuffer widths that hold a display of w pixels. */
int fbw_for(int w) {
    return (w + kGsPageWidth - 1) / kGsPageWidth;
}

/** The size of a target the way the Sizes contract states it, computed from the case inputs. */
sys::Size expected_target(int fbw, int rows, int percent) {
    return {std::max(1, fbw * kGsPageWidth * percent / kNativePercent),
            std::max(1, rows * percent / kNativePercent)};
}

/** The size of a GS target is the width and the rows times the scale, at least one each, for every
 *  size at every scale. */
void target_size_matrix() {
    for (const SizeCase &s : {kGsDisplays[0], kGsDisplays[1], kHugeWindow}) {
        for (const int percent : kScales) {
            const sys::Size got = renderer::gs_target_size(uint32_t(fbw_for(s.w)), s.h, percent);
            const sys::Size want = expected_target(fbw_for(s.w), s.h, percent);
            CHECK(got.w == want.w && got.h == want.h);
        }
    }
    const sys::Size floor_size = renderer::gs_target_size(0, 0, kScales[0]);
    CHECK(floor_size.w == 1 && floor_size.h == 1);
    const sys::Size thin = renderer::gs_target_size(1, 1, kScales[0]);
    CHECK(thin.w == kGsPageWidth * kScales[0] / kNativePercent && thin.h == 1);
}

/** The fitted output is the whole output, or the largest 16 by 9 area centered, at any size. */
void fit_output_matrix() {
    for (const SizeCase &s : {kGsDisplays[0], kGsDisplays[1], kHugeWindow}) {
        const sys::Size out{s.w, s.h};
        const sys::Rect whole = sys::fit_output(out, false);
        CHECK(whole.x == 0 && whole.y == 0 && whole.w == s.w && whole.h == s.h);
        const sys::Rect wide = sys::fit_output(out, true);
        CHECK(wide.x >= 0 && wide.y >= 0 && wide.x + wide.w <= s.w && wide.y + wide.h <= s.h);
        CHECK(wide.x == (s.w - wide.w) / 2 && wide.y == (s.h - wide.h) / 2);
        CHECK(wide.w == s.w || wide.h == s.h); // it fills one axis
    }
}

/** One flat full screen sprite of a display, which the bridge turns into the clear of a target. */
renderer::GsDraw flat_sprite(int fbw, SizeCase s) {
    renderer::GsDraw draw{};
    draw.kind = renderer::GsPrimitive::Sprite;
    draw.vertex_count = 2;
    for (int i = 0; i < 2; ++i) {
        renderer::GsVertex &v = draw.vertices[i];
        v.x = i ? float(s.w) : 0.0f;
        v.y = i ? float(s.h) : 0.0f;
        v.r = v.g = v.b = v.a = test::kGuestOneByte;
    }
    draw.target = {0, 0x30, 0, uint32_t(fbw), 0, 0, true, 0, s.w - 1, 0, s.h - 1};
    return draw;
}

/** Draws a flat sprite over a display and presents it, returning the display the device shows. */
sys::GpuDisplay present_display(SizeCase s, int percent) {
    renderer::gs_gpu_set_scale_percent(percent);
    renderer::gs_gpu_draw(flat_sprite(fbw_for(s.w), s));
    const renderer::GsDisplay display{0, uint32_t(fbw_for(s.w)), 0, 0, 0, s.w, s.h, false, 0};
    sys::GpuDisplay shown;
    CHECK(renderer::gs_gpu_present(display, shown));
    return shown;
}

/** The source pixel a nearest sample reads for a destination pixel: the one under the center of
 *  the destination pixel when the source is stretched over the destination. */
int nearest_source(int dest_pixel, int dest_extent, int source_extent) {
    return int((int64_t(dest_pixel) * 2 + 1) * source_extent / (int64_t(dest_extent) * 2));
}

/** The display source is the display rectangle times the scale, the target is the width unit times
 *  the scale, and the show lands in the fitted output, for every odd display at every scale. */
void bridge_display_matrix() {
    for (const SizeCase &s : kGsDisplays) {
        for (const int percent : kScales) {
            renderer::gs_gpu_reset();
            const sys::GpuDisplay shown = present_display(s, percent);
            test::FakeGpuDevice fake(kTypicalMaxSide * 2);
            CHECK(sys::gpu_service(fake) >= 1);
            const sys::Size want = expected_target(fbw_for(s.w), s.h, percent);
            CHECK(fake.size_of(shown.target).w == want.w);
            CHECK(shown.source.x == 0 && shown.source.y == 0);
            CHECK(shown.source.w == s.w * percent / kNativePercent);
            CHECK(shown.source.h == s.h * percent / kNativePercent);
            const sys::Rect dest = sys::fit_output({s.w, s.h}, false);
            CHECK(nearest_source(0, dest.w, shown.source.w) <= shown.source.w / dest.w);
            CHECK(nearest_source(dest.w - 1, dest.w, shown.source.w) == shown.source.w - 1);
            CHECK(nearest_source(dest.h - 1, dest.h, shown.source.h) == shown.source.h - 1);
            fake.show(shown, dest, {}, nullptr);
            CHECK(fake.shows().size() == 1 && fake.shows()[0].dest.w == s.w);
            CHECK(fake.shows()[0].dest.h == s.h && fake.shows()[0].display.target == shown.target);
        }
    }
}

/** A new scale in the middle of a run resizes the live target instead of making another. */
void scale_change_resizes() {
    const SizeCase s = kGsDisplays[0];
    renderer::gs_gpu_reset();
    const sys::GpuDisplay before = present_display(s, kNativePercent);
    test::FakeGpuDevice fake(kTypicalMaxSide * 2);
    (void)sys::gpu_service(fake);
    const sys::GpuDisplay after = present_display(s, kDoubledPercent);
    (void)sys::gpu_service(fake);
    CHECK(after.target == before.target);
    bool resized = false;
    for (const sys::GpuCommand &c : fake.commands()) {
        if (c.kind == sys::GpuCommand::Kind::ResizeTarget && c.target == before.target) {
            resized = c.size.w == fbw_for(s.w) * kGsPageWidth * kDoubledPercent / kNativePercent &&
                      c.size.h >= s.h * kDoubledPercent / kNativePercent;
        }
    }
    CHECK(resized);
    CHECK(after.source.w == s.w * kDoubledPercent / kNativePercent);
}

/** Asks the device for its limit before it makes a target, as the bridge does. */
bool fits(const sys::GpuDevice &device, sys::Size size) {
    return size.w <= device.max_size() && size.h <= device.max_size();
}

/** A window past any GPU is only a viewport, and a target that size is refused up front and fails
 *  fast when forced. The fake stores no pixel, so a huge size costs nothing to hold. */
void huge_sizes_fail_fast() {
    test::FakeGpuDevice limited(kTypicalMaxSide), roomy(kUnlimitedSide);
    const int fbw = fbw_for(kHugeWindow.w);
    const sys::Size target = renderer::gs_target_size(uint32_t(fbw), kHugeWindow.h, kNativePercent);
    CHECK(!fits(limited, target) && fits(roomy, target));
    sys::GpuCommand create;
    create.kind = sys::GpuCommand::Kind::CreateTarget;
    create.target = test::kSceneTarget;
    create.size = target;
    sys::GpuCommandList list;
    list.commands = {create};
    bool too_large = false;
    try {
        limited.replay(list);
    } catch (const std::length_error &) {
        too_large = true;
    }
    CHECK(too_large && limited.commands().empty());
    roomy.replay(list);
    CHECK(roomy.size_of(test::kSceneTarget).w == target.w && roomy.replays() == 1);
    const sys::Size window{kHugeWindow.w, kHugeWindow.h};
    for (const bool widescreen : {false, true}) {
        const sys::Rect dest = sys::fit_output(window, widescreen);
        roomy.show({test::kSceneTarget, {0, 0, target.w, target.h}, 0, 0, 0}, dest, {}, nullptr);
        CHECK(roomy.shows().back().dest.w == dest.w && roomy.shows().back().dest.h == dest.h);
    }
}

/** Paints a marker square of side pixels at the corner pixel of a source rectangle. */
void add_marker(sys::GpuCommandList &list, sys::Size target, test::Corners at, test::Tint tint) {
    sys::GpuPipeline pipeline;
    pipeline.scissor = {0, 0, target.w, target.h};
    test::draw_quad(list, pipeline, at, tint, 0.5f);
}

/** The last pixel of the last line of an odd display lands on the corner of an output of the same
 *  size, at the scale the target was drawn in, and so does the first. */
void corner_pixel_lands(SizeCase s, int percent) {
    const sys::Size target = renderer::gs_target_size(uint32_t(fbw_for(s.w)), s.h, percent);
    const sys::Rect source{0, 0, s.w * percent / kNativePercent, s.h * percent / kNativePercent};
    const float side = float(percent) / float(kNativePercent);
    sys::GpuCommand create;
    create.kind = sys::GpuCommand::Kind::CreateTarget;
    create.target = test::kSceneTarget;
    create.size = target;
    sys::GpuCommand pass;
    pass.kind = sys::GpuCommand::Kind::Pass;
    pass.pass.color = test::kSceneTarget;
    pass.pass.clear_color = test::kSceneBlack;
    sys::GpuCommandList list;
    list.commands = {create, pass};
    const test::Tint red{1.99f, 0, 0, 1.0f}, green{0, 1.99f, 0, 1.0f};
    add_marker(list, target, {0, 0, side, side}, red);
    add_marker(list, target,
               {float(source.w) - side, float(source.h) - side, float(source.w), float(source.h)},
               green);
    sys::SoftGpuDevice device;
    device.replay(list);
    device.set_output({s.w, s.h});
    device.show({test::kSceneTarget, source, 0, 0, 0}, sys::fit_output({s.w, s.h}, false), {},
                nullptr);
    const auto &canvas = device.canvas();
    CHECK(canvas.size() == size_t(s.w) * size_t(s.h));
    CHECK(canvas.front() == 0xFF0000FFu && canvas.back() == 0xFF00FF00u);
}

/** Totals one run: the lists that reached the device and the pictures it showed. */
struct Counts {
    size_t lists = 0, shows = 0;
};

/** Runs ticks guest fields through the queue and the fake as the host loop does: one list per
 *  tick, the queue replayed at every present, and a show for each field the cap admits and for
 *  each extra present the unlocked rate fits inside the tick. */
Counts run_ticks(const TsOptions &options, bool pal, uint64_t ticks) {
    test::FakeGpuDevice fake(kTypicalMaxSide);
    renderer::FramePacer pacer;
    const int present_hz =
        sys::unlocked_present_hz(options.unlock != 0, options.cap_policy, options.cap_hz);
    const sys::Rect dest{0, 0, 1, 1};
    for (uint64_t tick = 0; tick < ticks; ++tick) {
        const uint64_t start = sys::tick_start_ns(tick, pal);
        const uint64_t length = sys::tick_start_ns(tick + 1, pal) - start;
        sys::gpu_enqueue({});
        (void)sys::gpu_service(fake);
        if (!pacer.due(start, options)) {
            continue;
        }
        fake.show({}, dest, {}, nullptr);
        uint64_t last = start;
        while (const uint64_t next =
                   sys::next_extra_present_ns(start, length, last, present_hz, 0)) {
            (void)sys::gpu_service(fake);
            fake.show({}, dest, {}, nullptr);
            last = next;
        }
    }
    return {fake.replays(), fake.shows().size()};
}

/** The count of whole presents a rate holds in the time of ticks: floor(hz times the span). */
uint64_t grid_count(int hz, bool pal, uint64_t ticks) {
    return uint64_t(hz) * sys::tick_start_ns(ticks, pal) / sys::kNsPerSecond;
}

/** The options of a fixed cap, with or without the unlock. */
TsOptions fixed_cap(int hz, bool unlock) {
    TsOptions options;
    options.cap_policy = int(sys::CapPolicy::Fixed);
    options.cap_hz = hz;
    options.unlock = unlock ? 1 : 0;
    return options;
}

/** A cap under the tick rate shows the grid of its own rate and still replays every list, because
 *  a field the cap skips is replayed all the same. */
void cap_below_tick_rate() {
    const Counts odd = run_ticks(fixed_cap(kOddCapBelow, false), false, kTicks);
    const uint64_t want = grid_count(kOddCapBelow, false, kTicks);
    CHECK(odd.lists == kTicks);
    CHECK(odd.shows + 1 >= want && odd.shows <= want + 1);
}

/** The guest fields themselves show once per tick and replay once per tick. */
void guest_fields() {
    const Counts ntsc = run_ticks(fixed_cap(kNtscCapHz, false), false, kTicks);
    const Counts pal = run_ticks(fixed_cap(kPalCapHz, false), true, kTicks);
    CHECK(ntsc.shows == kTicks && ntsc.lists == kTicks);
    CHECK(pal.shows == kTicks && pal.lists == kTicks);
}

/** Presents above the tick rate: every tick shows once at its start and then once per period that
 *  fits inside it, so the count follows the formula of the pacer and never falls under the grid. */
void unlocked_rates() {
    for (const int hz : {kOddCapAbove, kDeclaredUnlocked[0], kDeclaredUnlocked[1]}) {
        const Counts counts = run_ticks(fixed_cap(hz, true), false, kTicks);
        const uint64_t period = sys::kNsPerSecond / uint64_t(hz);
        uint64_t want = 0;
        for (uint64_t tick = 0; tick < kTicks; ++tick) {
            const uint64_t length =
                sys::tick_start_ns(tick + 1, false) - sys::tick_start_ns(tick, false);
            want += 1 + (length - 1) / period;
        }
        CHECK(counts.lists == kTicks);
        CHECK(counts.shows == want);
        CHECK(counts.shows + 1 >= grid_count(hz, false, kTicks));
    }
}
} // namespace

/** Runs every case inside the budget. */
int main(int argc, char **argv) {
    test_begin();
    if (argc > 1 && std::string_view(argv[1]) == "heavy") {
        // The soft device shows whole odd outputs pixel by pixel, which no unit budget holds.
        test_disarm();
        corner_pixel_lands(kGsDisplays[0], kNativePercent);
        corner_pixel_lands(kGsDisplays[1], kDoubledPercent);
        return test_finish();
    }
    target_size_matrix();
    fit_output_matrix();
    bridge_display_matrix();
    scale_change_resizes();
    huge_sizes_fail_fast();
    cap_below_tick_rate();
    guest_fields();
    unlocked_rates();
    return test_finish();
}
