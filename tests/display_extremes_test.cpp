// SPDX-License-Identifier: GPL-3.0-or-later
// Extreme rates and outputs on a fake clock and a fake display. Unlocked rates up to 2000 Hz and
// odd ones hold their cadence. Outputs from 4:3 through 48:9, tall phones and 100000 pixels wide
// keep the picture, the menu and the frame counter inside them, and no GPU object outgrows the
// limit of its device.
#include "audio_fake.h"
#include "client/in_pointer.h"
#include "dfs_check.h"
#include "fakes/fake_gpu.h"
#include "menu_art_fake.h"
#include "renderer/r_gs_gpu.h"
#include "renderer/r_public.h"
#include "renderer/r_ui.h"
#include "sys/sys_gpu.h"
#include "sys/sys_time.h"
#include "ui/ui_public.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <vector>

using namespace dfs;

namespace {
/** Caps above the tick rate, common and odd, up to the highest one. */
constexpr int kRates[] = {61, 144, 240, 500, 984, 1000, 1337, 2000};
/** The idle guard of the host, a late wake and the cost of one draw. */
constexpr uint64_t kGuardNs = 500000, kLateNs = 50000, kDrawNs = 100000;
/** A draw that is slower than the period of a high rate. */
constexpr uint64_t kSlowDrawNs = 3000000;
/** The slice the guest kernel waits in while it looks for interrupts. */
constexpr uint64_t kSliceNs = 1000000;
/** Ticks of one rate case, one second of NTSC fields. */
constexpr uint64_t kTicks = 60;

/** Outputs a player can have: 4:3, 16:10, 16:9, 21:9, 32:9, 48:9, tall phones, 100000 pixels wide
 *  and sizes no table lists. */
constexpr sys::Size kOutputs[] = {{640, 480},     {1920, 1200},    {1920, 1080},    {2560, 1080},
                                  {3840, 1080},   {5760, 1080},    {1080, 2340},    {1170, 2532},
                                  {1440, 3200},   {100000, 75000}, {100000, 56250}, {100000, 18750},
                                  {20000, 10984}, {1337, 777},     {419, 1999}};
/** Outputs without a usable shape. Nothing in them may crash. */
constexpr sys::Size kDegenerate[] = {{0, 0},      {-5, 100},   {100, -5},       {1, 1},
                                     {100000, 1}, {1, 100000}, {100000, 100000}};
/** The widest and narrowest picture of Widescreen. */
constexpr double kWide = 16.0 / 9.0, kUltrawide = 32.0 / 9.0;
/** GPU limits: the smallest a device may have and a common one. */
constexpr int kSides[] = {sys::kGpuAssumedSide, 16384};
/** The GS field the pipeline case draws, and the texture that reads a target past its width. */
constexpr int kFieldWidth = 640, kFieldRows = 224, kTextureWidth = 1024, kTextureRows = 256;
constexpr uint32_t kFieldFbw = 10, kSideFbp = 0x2000;

/** A clock that only moves when the code under test waits or draws. */
struct FakeClock {
    uint64_t now = 0, late = 0, cost = 0;
    std::vector<uint64_t> drawn;
    std::vector<double> alphas;
    int run(const sys::IdleSchedule &plan, sys::Cadence &cadence) {
        return sys::present_between(
            plan, cadence, [this](uint64_t until) { return now = std::max(now, until) + late; },
            [this](double alpha) {
                drawn.push_back(now);
                alphas.push_back(alpha);
                return now += cost;
            });
    }
    /** Waits for the end of the tick as the guest kernel does, one slice at a time. */
    int tick(uint64_t start, int hz) {
        const uint64_t end = start + sys::kNtscFieldNs;
        sys::Cadence cadence;
        cadence.slot_ns = start;
        int shown = 0;
        for (now = start; now < end;) {
            const uint64_t until = std::min(end, now + kSliceNs);
            shown += run({until, start, sys::kNtscFieldNs, uint32_t(hz) * 1000, kGuardNs}, cadence);
            now = std::max(now, until);
        }
        return shown;
    }
};

/** Every period that fits a tick is presented, though the guest waits in slices shorter than the
 *  period, each wake is late and each draw takes time. */
void cadence_holds() {
    for (const int hz : kRates) {
        const uint64_t period = sys::cap_period_ns(uint32_t(hz) * 1000);
        const uint64_t per_tick = (sys::kNtscFieldNs - std::max(kGuardNs, period) - 1) / period;
        FakeClock clock;
        clock.late = kLateNs;
        clock.cost = kDrawNs;
        uint64_t shown = 0;
        for (uint64_t tick = 0; tick < kTicks; ++tick) {
            shown += uint64_t(clock.tick(tick * sys::kNtscFieldNs, hz));
        }
        CHECK(shown == per_tick * kTicks);
        CHECK(std::all_of(clock.alphas.begin(), clock.alphas.end(),
                          [](double a) { return a > 0.0 && a <= 1.0; }));
    }
}

/** A draw slower than the period runs back to back and ends with the tick. A stall is made up by
 *  one present and never by a burst. A wait that ends before the next slot shows nothing. */
void slow_and_late_hosts() {
    constexpr uint64_t period = sys::kNsPerSecond / 2000, stall = 5000000, cost = period / 10;
    const sys::IdleSchedule plan{sys::kNtscFieldNs, 0, sys::kNtscFieldNs, 2000000, kGuardNs};
    FakeClock slow;
    slow.cost = kSlowDrawNs;
    sys::Cadence slot;
    const int shown = slow.run(plan, slot);
    CHECK(shown >= 5 && shown <= 6);

    uint64_t now = 0;
    sys::Cadence late_slot;
    std::vector<uint64_t> drawn;
    (void)sys::present_between(
        plan, late_slot,
        [&](uint64_t until) {
            now = std::max(now, until) + (drawn.empty() ? stall : 0);
            return now;
        },
        [&](double) {
            drawn.push_back(now);
            return now += cost;
        });
    int close = 0;
    for (size_t i = 1; i < drawn.size(); ++i) {
        close += drawn[i] - drawn[i - 1] < period ? 1 : 0;
    }
    CHECK(drawn.size() > 1 && close <= 1);

    FakeClock early;
    sys::Cadence early_slot;
    CHECK(early.run({period, 0, sys::kNtscFieldNs, 2000000, kGuardNs}, early_slot) == 0);
}

/** The gameplay pacer shows every field under a cap above the field rate. */
void pacer_caps() {
    for (const uint32_t cap : {144, 240, 500, 984, 1000, 2000}) {
        sys::Pacer pacer;
        uint64_t shown = 0;
        for (uint64_t i = 1; i <= kTicks; ++i) {
            shown += pacer.due(i * sys::kNtscFieldNs, cap * 1000) ? 1 : 0;
        }
        CHECK(shown == kTicks);
    }
    constexpr uint64_t field = sys::kNsPerSecond / 2000;
    sys::Pacer half;
    uint64_t shown = 0;
    for (uint64_t i = 1; i <= 2000; ++i) {
        shown += half.due(i * field, 1000000) ? 1 : 0;
    }
    CHECK(shown >= 999 && shown <= 1001);
}

/** Says whether a rectangle lies inside an output and in its middle. */
bool centered_inside(sys::Rect r, sys::Size out) {
    const int w = std::max(out.w, 0), h = std::max(out.h, 0);
    return r.x >= 0 && r.y >= 0 && r.w >= 0 && r.h >= 0 && r.x + r.w <= w && r.y + r.h <= h &&
           r.x == (w - r.w) / 2 && r.y == (h - r.h) / 2;
}

/** The picture is the largest 4:3 area, or with Widescreen the largest from 16:9 to 32:9. */
void placement() {
    // A quarter turn swaps the sides of the picture, and the kept turn reads back.
    const sys::Size upright{1920, 1080};
    CHECK(sys::turned_size(upright, 1).w == 1080 && sys::turned_size(upright, 3).h == 1920);
    CHECK(sys::turned_size(upright, 0).w == 1920 && sys::turned_size(upright, 2).h == 1080);
    sys::set_screen_turns(3);
    CHECK(sys::screen_turns() == 3);
    sys::set_screen_turns(0);
    for (const sys::Size out : kOutputs) {
        const sys::Rect base = sys::fit_output(out, false);
        CHECK(centered_inside(base, out));
        CHECK(base.w == out.w || base.h == out.h);
        CHECK(std::abs(base.w - base.h * double(sys::kBaseAspect)) <= 2.0);
        const sys::Rect wide = sys::fit_output(out, true);
        const double want = std::clamp(double(out.w) / out.h, kWide, kUltrawide);
        CHECK(centered_inside(wide, out));
        CHECK(wide.w == out.w || wide.h == out.h);
        CHECK(std::abs(wide.w - wide.h * want) <= want + 1.0);
        const float widened = sys::view_aspect_scale(out, true);
        CHECK(widened >= 1.0f && widened <= float(kUltrawide / sys::kBaseAspect) + 0.01f);
    }
    for (const sys::Size out : kDegenerate) {
        CHECK(centered_inside(sys::fit_output(out, false), out));
        CHECK(centered_inside(sys::fit_output(out, true), out));
        CHECK(std::isfinite(sys::view_aspect_scale(out, true)));
    }
}

/** No scale asked for by an output or an option makes a target past the limit of the device. */
void scale_clamp() {
    constexpr sys::Size span{renderer::kGsSpanPixels, renderer::kGsSpanPixels};
    constexpr uint32_t span_fbw = renderer::kGsSpanPixels / 64;
    std::vector<sys::Scale> wanted;
    for (const int percent : {0, 1, 100, 200, 100000, INT_MAX}) {
        TsOptions options;
        options.render_scale = percent;
        for (const sys::Size out : kOutputs) {
            wanted.push_back(renderer::target_scale(options, out, kFieldRows));
        }
        for (const sys::Size out : kDegenerate) {
            wanted.push_back(renderer::target_scale(options, out, 1));
        }
    }
    for (const int side : {sys::kGpuAssumedSide, 4096, 16384, 32768}) {
        for (const sys::Scale scale : wanted) {
            const sys::Size got =
                renderer::gs_target_size(span_fbw, span.h, sys::fit_scale(scale, span, side));
            CHECK(got.w >= 1 && got.h >= 1 && got.w <= side && got.h <= side);
        }
    }
}

/** A flat sprite over a whole target of the field width. */
renderer::GsDraw sprite(uint32_t fbp) {
    renderer::GsDraw draw{};
    draw.kind = renderer::GsPrimitive::Sprite;
    draw.vertex_count = 2;
    draw.vertices[1].x = float(kFieldWidth);
    draw.vertices[1].y = float(kFieldRows);
    draw.target = {0, 0x30, fbp, kFieldFbw, 0, 0, true, 0, kFieldWidth - 1, 0, kFieldRows - 1};
    return draw;
}

/** Draws a target, reads it through a texture wider than it and shows it in each output. The fake
 *  refuses an object past its limit, which stops the service with an error. */
void pipeline_stays_in_limits() {
    for (const int side : kSides) {
        renderer::gs_gpu_reset();
        test::FakeGpu fake(side);
        sys::gpu_note_limits(fake.api());
        const TsOptions options;
        for (const sys::Size out : kOutputs) {
            renderer::gs_gpu_set_scale(renderer::target_scale(options, out, kFieldRows));
            renderer::gs_gpu_draw(sprite(kSideFbp));
            renderer::GsDraw read = sprite(0);
            read.texture.enabled = true;
            std::fill(std::begin(read.texture.levels), std::end(read.texture.levels),
                      renderer::kNoTexture);
            read.texture.tbp = kSideFbp;
            read.texture.tbw = kFieldFbw;
            read.texture.width = kTextureWidth;
            read.texture.height = kTextureRows;
            renderer::gs_gpu_draw(read);
            const renderer::GsDisplay display{0,           kFieldFbw,  0,     0, 0,
                                              kFieldWidth, kFieldRows, false, 0};
            sys::GpuDisplay shown;
            CHECK(renderer::gs_gpu_present(display, shown));
            (void)sys::gpu_service(fake.api());
            const MoTechGpuRect size = fake.size_of(shown.target);
            CHECK(size.width >= 1 && size.width <= side && size.height <= side);
            sys::gpu_show(fake.api(), shown, out, {}, nullptr);
            const MoTechGpuRect dest = fake.shows().back().show.dest;
            const sys::Rect placed = sys::fit_output(out, true);
            CHECK(dest.width == placed.w && dest.height == placed.h);
        }
        CHECK(renderer::gs_gpu_counters().unsupported_texture == 0);
        renderer::gs_gpu_reset();
        (void)sys::gpu_service(fake.api());
    }
}

/** The device maps the overlay onto the picture it places, so both have one size in every output
 *  and the menu and the counter are never stretched. */
void overlay_is_not_stretched() {
    test::FakeGpu fake(16384);
    for (const sys::Size out : kOutputs) {
        for (const bool widescreen : {false, true}) {
            TsOptions options;
            options.widescreen = widescreen ? 1 : 0;
            const sys::Size design = renderer::overlay_design(out, options);
            sys::gpu_show(fake.api(), {}, out, renderer::presentation(options), nullptr);
            const MoTechGpuRect dest = fake.shows().back().show.dest;
            CHECK(design.w == dest.width && design.h == dest.height);
        }
    }
}

/** A sink that keeps the bounds of everything the menu draws. */
struct Bounds final : ui::QuadSink {
    float left = 0, top = 0, right = 0, bottom = 0;
    size_t quads = 0;
    void add(float x0, float y0, float x1, float y1) {
        left = std::min(left, x0);
        top = std::min(top, y0);
        right = std::max(right, x1);
        bottom = std::max(bottom, y1);
        ++quads;
    }
    bool use_icons(std::span<const uint32_t>, sys::Size) override {
        return true;
    }
    bool icons_ready() const override {
        return true;
    }
    void clip(const sys::Rect *) override {}
    void fill(sys::Rect r, uint32_t) override {
        add(float(r.x), float(r.y), float(r.x + r.w), float(r.y + r.h));
    }
    void shape(const sys::MenuRect &, const sys::MenuRect &to, uint32_t) override {
        add(to.x, to.y, to.x + to.w, to.y + to.h);
    }
    void picture(const sys::MenuImage &, const sys::MenuRect &, sys::Rect dest, uint32_t) override {
        fill(dest, 0);
    }
    void icon(sys::Rect, sys::Rect dest, uint32_t) override {
        fill(dest, 0);
    }
    bool within(sys::Size out) const {
        return left >= -1.0f && top >= -1.0f && right <= float(out.w) + 1.0f &&
               bottom <= float(out.h) + 1.0f;
    }
};

/** Options that live in the test. */
struct Settings : AudioSettings {
    TsOptions value;
    const TsOptions &effective() const override {
        return value;
    }
    std::string request(const TsOptions &next) override {
        value = next;
        return {};
    }
};

/** The whole menu page and the frame counter stay inside every output. */
void menu_and_hud_fit() {
    Settings settings;
    OptionsMenu menu(settings);
    menu.open(OptionsContext::Pause);
    menu.advance(kOptionsPageSeconds);
    for (const sys::Size out : kOutputs) {
        const auto layout = menu_layout(menu.part(), 0, out.w, out.h, false);
        CHECK(!layout.place(menu.page_rows()).empty());
        Bounds page;
        MenuRenderer{page}.draw(menu, layout, MOTECH_PROMPT_KEYBOARD, std::nullopt);
        CHECK(page.quads > 0 && page.within(out));
        Bounds hud;
        MenuRenderer{hud}.fps_hud(out, 2000, 0.0f);
        CHECK(hud.quads > 0 && hud.within(out));
    }
    for (const sys::Size out : kDegenerate) {
        const auto layout = menu_layout(menu.part(), 0, out.w, out.h, false);
        CHECK(std::isfinite(layout.view.scale));
        Bounds drawn;
        MenuRenderer{drawn}.fps_hud(out, 2000, 0.0f);
        // No host hands the menu an output without an area: it lays out nothing and is not drawn.
        if (out.w > 0 && out.h > 0) {
            MenuRenderer{drawn}.draw(menu, layout, MOTECH_PROMPT_KEYBOARD, std::nullopt);
        } else {
            CHECK(layout.view.scale == 0.0f && drawn.quads == 0);
        }
        CHECK(std::isfinite(drawn.right) && std::isfinite(drawn.bottom));
    }
}
} // namespace

/** Runs every case inside the budget. */
int main() {
    test_begin();
    use_fake_art();
    cadence_holds();
    slow_and_late_hosts();
    pacer_caps();
    placement();
    scale_clamp();
    pipeline_stays_in_limits();
    overlay_is_not_stretched();
    menu_and_hud_fit();
    return test_finish();
}
