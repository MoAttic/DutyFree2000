// SPDX-License-Identifier: GPL-3.0-or-later
// Dynamic sizes and rates of the GPU path. Every size and every rate here is an input of a case,
// never a constant of the code: odd GS displays, a window far past any GPU limit, a scale change
// in the middle of a run, and caps and unlocked rates that no table lists. The recording fake
// counts lists and shows. The picture test proves the corner pixels of the odd displays.
#include "dfs_check.h"
#include "fakes/fake_gpu.h"
#include "renderer/r_gs_gpu.h"
#include "renderer/r_gs_gpu_bridge.h"
#include "renderer/r_public.h"
#include "sys/sys_gpu.h"
#include "sys/sys_motech.h"
#include "sys/sys_time.h"
#include "ui/ui_options.h"
#include <algorithm>
#include <cstdlib>
#include <stdexcept>
#include <utility>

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
/** The NTSC and PAL frames that a split screen shares, and the scales they are cut at. */
constexpr SizeCase kSplitDisplays[] = {{640, 448}, {640, 512}};
constexpr int kSplitScales[] = {50, 100, 150, 200, 37, 183};
/** The views and the columns of two rows, two columns and four quarters. */
constexpr std::pair<uint32_t, uint32_t> kSplits[] = {{2, 1}, {2, 2}, {4, 2}};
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
/** The cap options of the rate matrix: odd ones no table lists, then the declared ones above the
 * tick rate. */
constexpr int kOddCapBelow = 37;
constexpr int kOddCapAbove = 984;
constexpr int kDeclaredAbove[] = {144, 2000};
/** The refresh of the modelled display, in millihertz. */
constexpr uint32_t kDisplayMhz = 60000;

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
            const sys::Size got =
                renderer::gs_target_size(uint32_t(fbw_for(s.w)), s.h, sys::percent_scale(percent));
            const sys::Size want = expected_target(fbw_for(s.w), s.h, percent);
            CHECK(got.w == want.w && got.h == want.h);
        }
    }
    const sys::Scale half = sys::percent_scale(kScales[0]);
    const sys::Size floor_size = renderer::gs_target_size(0, 0, half);
    CHECK(floor_size.w == 1 && floor_size.h == 1);
    const sys::Size thin = renderer::gs_target_size(1, 1, half);
    CHECK(thin.w == kGsPageWidth * kScales[0] / kNativePercent && thin.h == 1);
}

/** The fitted output is the largest 4 by 3 or 16 by 9 area centered, at any size. */
void fit_output_matrix() {
    for (const SizeCase &s : {kGsDisplays[0], kGsDisplays[1], kHugeWindow}) {
        const sys::Size out{s.w, s.h};
        const sys::Rect base = sys::fit_output(out, false);
        CHECK(base.x == (s.w - base.w) / 2 && base.y == (s.h - base.h) / 2);
        CHECK(base.w == s.w || base.h == s.h);
        CHECK(std::abs(base.w * 3 - base.h * 4) <= 4);
        const sys::Rect wide = sys::fit_output(out, true);
        CHECK(wide.x >= 0 && wide.y >= 0 && wide.x + wide.w <= s.w && wide.y + wide.h <= s.h);
        CHECK(wide.x == (s.w - wide.w) / 2 && wide.y == (s.h - wide.h) / 2);
        CHECK(wide.w == s.w || wide.h == s.h); // it fills one axis
    }
}

/** Holds one half or quarter view of a GS display against its cell of the MoTech grid. */
void check_split_view(const MoTechViewportGridLayout &grid, uint32_t view, SizeCase s,
                      int percent) {
    MoTechViewportCell cell{};
    CHECK(motech_viewport_grid_cell(&grid, view, &cell) == MOTECH_OK);
    const int w = s.w / int(grid.columns);
    const int h = s.h / int(grid.rows);
    renderer::GsTarget target{};
    target.sx0 = int(cell.column) * w;
    target.sx1 = target.sx0 + w - 1; // the GS counts the last pixel in
    target.sy0 = int(cell.row) * h;
    target.sy1 = target.sy0 + h - 1;
    const sys::Rect got = renderer::bridge::scissor_rect(target, sys::percent_scale(percent));
    // An edge that falls between two pixels may round to either one.
    const int slack = w * percent % kNativePercent || h * percent % kNativePercent ? 1 : 0;
    const MoTechViewportPixels &want = cell.scissor;
    CHECK(std::abs(got.x - want.px_x) <= slack && std::abs(got.y - want.px_y) <= slack);
    CHECK(std::abs(got.x + got.w - want.px_x - want.px_w) <= slack);
    CHECK(std::abs(got.y + got.h - want.px_y - want.px_h) <= slack);
}

/** Views that share the screen in halves and quarters land on the cells of the MoTech grid, at
 *  every render scale and at two that no option lists. */
void split_views_match_the_grid() {
    for (const SizeCase &s : kSplitDisplays) {
        for (const int percent : kSplitScales) {
            const sys::Scale scale = sys::percent_scale(percent);
            for (const auto &[views, columns] : kSplits) {
                MoTechViewportGridSpec spec{};
                spec.area = {0, 0, int32_t(scale.edge(s.w)), int32_t(scale.edge(s.h))};
                spec.count = views;
                spec.columns = columns;
                spec.cell_aspect = sys::kBaseAspect;
                MoTechViewportGridLayout grid{};
                CHECK(motech_viewport_grid_plan(&spec, &grid) == MOTECH_OK);
                for (uint32_t view = 0; view < views; ++view) {
                    check_split_view(grid, view, s, percent);
                }
            }
        }
    }
}

/** The parts of a split screen cover their rows edge to edge, for any number of views: no pixel
 *  lies between two of them or in both, and their sizes differ by a pixel at most. */
void split_views_leave_no_seam() {
    for (const SizeCase &s : {SizeCase{640, 224}, SizeCase{640, 256}, kGsDisplays[0]}) {
        for (const uint32_t views : {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 16u, 33u}) {
            const sys::Rect first = sys::split_view({s.w, s.h}, views, 0);
            CHECK(first.x == 0 && first.y == 0);
            sys::Rect last = first;
            for (uint32_t view = 1; view < views; ++view) {
                const sys::Rect now = sys::split_view({s.w, s.h}, views, view);
                CHECK(std::abs(now.w - first.w) <= 1 && std::abs(now.h - first.h) <= 1);
                if (now.x != 0) {
                    CHECK(now.x == last.x + last.w && now.y == last.y && now.h == last.h);
                } else {
                    CHECK(last.x + last.w == s.w && now.y == last.y + last.h);
                }
                last = now;
            }
            CHECK(last.y + last.h == s.h);
        }
    }
    // Three views leave the place of a fourth one empty.
    const sys::Rect empty = sys::split_view({640, 224}, 3, 3);
    CHECK(empty.x == 320 && empty.y == 112 && empty.w == 320 && empty.h == 112);
    bool refused = false;
    try {
        (void)sys::split_view({640, 224}, 4, 4);
    } catch (const std::invalid_argument &) {
        refused = true;
    }
    CHECK(refused);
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
        v.r = v.g = v.b = v.a = 128.0f; // one in guest bytes
    }
    draw.target = {0, 0x30, 0, uint32_t(fbw), 0, 0, true, 0, s.w - 1, 0, s.h - 1};
    return draw;
}

/** Draws a flat sprite over a display and presents it, returning the display the device shows. */
sys::GpuDisplay present_display(SizeCase s, sys::Scale scale) {
    renderer::gs_gpu_set_scale(scale);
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
            test::FakeGpu fake(kTypicalMaxSide * 2);
            sys::gpu_note_limits(fake.api());
            const sys::GpuDisplay shown = present_display(s, sys::percent_scale(percent));
            CHECK(sys::gpu_service(fake.api()) >= 1);
            const sys::Size want = expected_target(fbw_for(s.w), s.h, percent);
            CHECK(fake.size_of(shown.target).width == want.w);
            CHECK(shown.source.x == 0 && shown.source.y == 0);
            CHECK(shown.source.w == s.w * percent / kNativePercent);
            CHECK(shown.source.h == s.h * percent / kNativePercent);
            const sys::Rect dest{0, 0, s.w, s.h};
            const sys::Rect placed = sys::fit_output({s.w, s.h}, false);
            CHECK(nearest_source(0, dest.w, shown.source.w) <= shown.source.w / dest.w);
            CHECK(nearest_source(dest.w - 1, dest.w, shown.source.w) == shown.source.w - 1);
            CHECK(nearest_source(dest.h - 1, dest.h, shown.source.h) == shown.source.h - 1);
            sys::gpu_show(fake.api(), shown, {s.w, s.h}, {false}, nullptr);
            CHECK(fake.shows().size() == 1 && fake.shows()[0].show.dest.width == placed.w);
            CHECK(fake.shows()[0].show.dest.height == placed.h &&
                  fake.shows()[0].show.target == shown.target);
        }
    }
}

/** A new scale in the middle of a run resizes the live target instead of making another. */
void scale_change_resizes() {
    const SizeCase s = kGsDisplays[0];
    renderer::gs_gpu_reset();
    const sys::GpuDisplay before = present_display(s, {});
    test::FakeGpu fake(kTypicalMaxSide * 2);
    (void)sys::gpu_service(fake.api());
    const sys::GpuDisplay after = present_display(s, sys::percent_scale(kDoubledPercent));
    (void)sys::gpu_service(fake.api());
    CHECK(after.target == before.target);
    bool resized = false;
    for (const test::RecordedCommand &c : fake.of(MOTECH_GPU_RESIZE_TARGET)) {
        const auto &t = c.as.target;
        resized =
            resized || (t.target == before.target &&
                        t.width == fbw_for(s.w) * kGsPageWidth * kDoubledPercent / kNativePercent &&
                        t.height >= s.h * kDoubledPercent / kNativePercent);
    }
    CHECK(resized);
    CHECK(after.source.w == s.w * kDoubledPercent / kNativePercent);
}

/** The automatic scale follows a window that changes its size: the same target, resized in place,
 * has a row for each row of the window. A device that cannot hold that gets the largest it can. */
void automatic_scale_follows_the_window() {
    constexpr SizeCase kField = {640, 224};
    const TsOptions options;
    for (const int side : {sys::kGpuAssumedSide, kTypicalMaxSide, kTypicalMaxSide * 2}) {
        renderer::gs_gpu_reset();
        test::FakeGpu fake(side);
        sys::gpu_note_limits(fake.api());
        uint32_t name = MOTECH_GPU_NO_NAME;
        for (const SizeCase &window :
             {SizeCase{1280, 896}, kGsDisplays[0], kGsDisplays[1], kHugeWindow, kGsDisplays[0]}) {
            const sys::Scale scale =
                renderer::target_scale(options, {window.w, window.h}, kField.h);
            const sys::GpuDisplay shown = present_display(kField, scale);
            (void)sys::gpu_service(fake.api());
            CHECK(name == MOTECH_GPU_NO_NAME || shown.target == name);
            name = shown.target;
            const MoTechGpuRect size = fake.size_of(name);
            CHECK(size.width <= side && size.height <= side);
            const int placed = sys::fit_output({window.w, window.h}, true).h;
            const bool fits = int64_t(kField.w) * placed <= int64_t(side) * kField.h;
            CHECK(fits ? size.height == placed : size.width == side);
            CHECK(shown.source.w == size.width && shown.source.h == size.height);
            CHECK(shown.rows == kField.h);
            sys::gpu_show(fake.api(), shown, {window.w, window.h}, {}, nullptr);
            CHECK(fake.shows().back().show.dest.height == placed);
        }
    }
    // A target that comes later and is larger lowers the scale of the ones before it.
    renderer::gs_gpu_reset();
    test::FakeGpu fake(kTypicalMaxSide);
    sys::gpu_note_limits(fake.api());
    const sys::GpuDisplay small = present_display(kField, {20, 1});
    renderer::GsDraw wide = flat_sprite(32, {2048, 64});
    wide.target.fbp = 0x2000;
    renderer::gs_gpu_draw(wide);
    (void)present_display(kField, {20, 1});
    (void)sys::gpu_service(fake.api());
    CHECK(fake.size_of(small.target).width == 640 * 8);
    renderer::gs_gpu_reset();
    (void)sys::gpu_service(fake.api());
}

/** A window past any GPU is only a viewport, and a target that size stops the service with an
 *  error. The fake stores no pixel, so a huge size costs nothing to hold. */
void huge_sizes_fail_fast() {
    test::FakeGpu limited(kTypicalMaxSide), roomy(kUnlimitedSide);
    constexpr uint32_t kName = 1;
    const sys::Size target =
        renderer::gs_target_size(uint32_t(fbw_for(kHugeWindow.w)), kHugeWindow.h, {});
    const auto queue = [&] {
        sys::GpuList list;
        list.create_target(kName, target, true);
        sys::gpu_enqueue(std::move(list));
    };
    queue();
    bool too_large = false;
    try {
        (void)sys::gpu_service(limited.api());
    } catch (const std::runtime_error &) {
        too_large = true;
    }
    CHECK(too_large && limited.commands().empty());
    queue();
    CHECK(sys::gpu_service(roomy.api()) == 1 && roomy.size_of(kName).width == target.w);
    sys::GpuDisplay display;
    display.target = kName;
    display.source = {0, 0, target.w, target.h};
    const sys::Size window{kHugeWindow.w, kHugeWindow.h};
    for (const bool widescreen : {false, true}) {
        const sys::Rect dest = sys::fit_output(window, widescreen);
        sys::gpu_show(roomy.api(), display, window, {widescreen}, nullptr);
        const MoTechGpuRect placed = roomy.shows().back().show.dest;
        CHECK(placed.width == dest.w && placed.height == dest.h);
    }
}

/** Totals one run: the lists that reached the device and the pictures it showed. */
struct Counts {
    size_t lists = 0, shows = 0;
};

/** Runs ticks guest fields through the queue and the fake as the host loop does: one list per
 *  tick, the queue replayed at every present, and a show for each field the cap admits and for
 *  each extra present the unlocked rate fits inside the tick. */
Counts run_ticks(const TsOptions &options, bool pal, uint64_t ticks) {
    test::FakeGpu fake(kTypicalMaxSide);
    renderer::FramePacer pacer;
    const uint32_t cap = renderer::frame_cap_mhz(options, kDisplayMhz).value_or(0);
    for (uint64_t tick = 0; tick < ticks; ++tick) {
        const uint64_t start = motech_tick_rate_time_ns(sys::tick_rate(pal), tick);
        const uint64_t length = motech_tick_rate_time_ns(sys::tick_rate(pal), tick + 1) - start;
        sys::gpu_enqueue({});
        (void)sys::gpu_service(fake.api());
        if (!pacer.due(start, options, kDisplayMhz)) {
            continue;
        }
        sys::gpu_show(fake.api(), {}, {1, 1}, {}, nullptr);
        uint64_t last = start;
        while (const uint64_t next = sys::next_extra_present_ns(start, length, last, cap, 0)) {
            (void)sys::gpu_service(fake.api());
            sys::gpu_show(fake.api(), {}, {1, 1}, {}, nullptr);
            last = next;
        }
    }
    return {fake.replays(), fake.shows().size()};
}

/** The count of whole presents a rate holds in the time of ticks: floor(hz times the span). */
uint64_t grid_count(int hz, bool pal, uint64_t ticks) {
    return uint64_t(hz) * motech_tick_rate_time_ns(sys::tick_rate(pal), ticks) / sys::kNsPerSecond;
}

/** The options of a numeric Frame Limit. */
TsOptions fixed_cap(int hz) {
    TsOptions options;
    options.frame_limit = hz;
    return options;
}

/** A cap under the tick rate shows the grid of its own rate and still replays every list, because
 *  a field the cap skips is replayed all the same. */
void cap_below_tick_rate() {
    const Counts odd = run_ticks(fixed_cap(kOddCapBelow), false, kTicks);
    const uint64_t want = grid_count(kOddCapBelow, false, kTicks);
    CHECK(odd.lists == kTicks);
    CHECK(odd.shows + 1 >= want && odd.shows <= want + 1);
}

/** The guest fields themselves show once per tick and replay once per tick. */
void guest_fields() {
    const Counts ntsc = run_ticks(fixed_cap(kNtscCapHz), false, kTicks);
    const Counts pal = run_ticks(fixed_cap(kPalCapHz), true, kTicks);
    CHECK(ntsc.shows == kTicks && ntsc.lists == kTicks);
    CHECK(pal.shows == kTicks && pal.lists == kTicks);
}

/** Presents above the tick rate: every tick shows once at its start and then once per period that
 *  ends a period before the next tick, so the count never passes the cap. */
void rates_above_tick() {
    for (const int hz : {kOddCapAbove, kDeclaredAbove[0], kDeclaredAbove[1]}) {
        const Counts counts = run_ticks(fixed_cap(hz), false, kTicks);
        const uint64_t period = sys::cap_period_ns(uint32_t(hz) * 1000);
        uint64_t want = 0;
        for (uint64_t tick = 0; tick < kTicks; ++tick) {
            const uint64_t length = motech_tick_rate_time_ns(sys::tick_rate(false), tick + 1) -
                                    motech_tick_rate_time_ns(sys::tick_rate(false), tick);
            want += 1 + (length - period - 1) / period;
        }
        CHECK(counts.lists == kTicks);
        CHECK(counts.shows == want);
        CHECK(counts.shows <= grid_count(hz, false, kTicks) + 1);
    }
}
} // namespace

/** Runs every case inside the budget. */
int main() {
    test_begin();
    target_size_matrix();
    fit_output_matrix();
    split_views_match_the_grid();
    split_views_leave_no_seam();
    bridge_display_matrix();
    scale_change_resizes();
    automatic_scale_follows_the_window();
    huge_sizes_fail_fast();
    cap_below_tick_rate();
    guest_fields();
    rates_above_tick();
    return test_finish();
}
