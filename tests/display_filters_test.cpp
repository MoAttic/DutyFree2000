// SPDX-License-Identifier: GPL-3.0-or-later
// The CRT and OLED care filters around a show: each alone, both and none, with an overlay that
// fills their room to the last quad. The recording fake holds what the device gets, and the
// software device shows that the lines follow the row rule of MoTech.
#include "dfs_check.h"
#include "fakes/fake_gpu.h"
#include "fakes/soft_gpu.h"
#include "renderer/r_public.h"
#include "sys/sys_gpu.h"
#include "sys/sys_motech.h"
#include "ui/ui_options.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <utility>

extern "C" {
#include <motech_crt.h>
}

using namespace dfs;

namespace {
/** The brightness that OLED care keeps at Strong, and how near a float has to come. */
constexpr float kStrongBrightness = 0.85f, kNear = 0.001f;
/** How far OLED care at Strong moves a picture of 1080 rows. */
constexpr int kStrongShift = 4;
/** The room for overlay runs and quads that the filters start with. */
constexpr size_t kRuns = 64, kQuads = 4096;
/** The gamma of the output. */
constexpr double kGamma = 2.2;

/** A placement with the two modes. */
sys::Presentation filtered(uint32_t crt, uint32_t oled_care) {
    sys::Presentation placement;
    placement.crt = crt;
    placement.oled_care = oled_care;
    return placement;
}

/** Shows a picture on the recording device and returns what the device got. */
test::RecordedShow shown(test::FakeGpu &fake, sys::Size window, const sys::Presentation &placement,
                         const sys::OverlayFrame *overlay = nullptr) {
    sys::GpuDisplay display;
    display.source = {0, 0, 640, 448};
    sys::gpu_show(fake.api(), display, window, placement, overlay);
    return fake.shows().back();
}

/** Tells whether a run is the lines of the CRT filter. */
bool is_lines(const MoTechGpuOverlayRun &run) {
    constexpr uint64_t kOwnBits = 0xFFFFFF;
    return (run.key & ~kOwnBits) == MOTECH_CRT_KEY && run.repeat == 1 && run.quad_count == 1;
}

/** How far apart two places lie on the longer axis. */
int shift_between(const MoTechGpuRect &a, const MoTechGpuRect &b) {
    return std::max(std::abs(a.x - b.x), std::abs(a.y - b.y));
}

/** The defaults of the player ask for no filter, and each option reaches the show by itself. */
void options_reach_the_show() {
    TsOptions options;
    sys::Presentation placement = renderer::presentation(options);
    CHECK(placement.crt == MOTECH_CRT_OFF && placement.oled_care == MOTECH_OLED_CARE_OFF);
    options.crt = MOTECH_CRT_ON;
    placement = renderer::presentation(options);
    CHECK(placement.crt == MOTECH_CRT_ON && placement.oled_care == MOTECH_OLED_CARE_OFF);
    options.crt = MOTECH_CRT_OFF;
    options.oled_care = MOTECH_OLED_CARE_GENTLE;
    placement = renderer::presentation(options);
    CHECK(placement.crt == MOTECH_CRT_OFF && placement.oled_care == MOTECH_OLED_CARE_GENTLE);
}

/** CRT adds the lines alone, OLED care dims and moves the show alone, and both do both. Off after
 *  any of them leaves the show as it was. */
void each_filter_has_its_own_switch() {
    test::FakeGpu fake;
    const sys::Size window{1920, 1080};
    const auto off = filtered(MOTECH_CRT_OFF, MOTECH_OLED_CARE_OFF);
    const auto plain = shown(fake, window, off);
    CHECK(plain.runs.empty() && plain.show.brightness == 1.0f);

    const auto lined = shown(fake, window, filtered(MOTECH_CRT_ON, MOTECH_OLED_CARE_OFF));
    CHECK(lined.runs.size() == 1 && is_lines(lined.runs[0]) && lined.show.brightness == 1.0f);
    CHECK(shift_between(lined.show.dest, plain.show.dest) == 0);

    const auto cared = shown(fake, window, filtered(MOTECH_CRT_OFF, MOTECH_OLED_CARE_STRONG));
    CHECK(cared.runs.empty() && std::fabs(cared.show.brightness - kStrongBrightness) < kNear);
    CHECK(cared.show.dest.width == plain.show.dest.width);
    CHECK(cared.show.dest.height == plain.show.dest.height);
    CHECK(shift_between(cared.show.dest, plain.show.dest) == kStrongShift);

    const auto both = shown(fake, window, filtered(MOTECH_CRT_ON, MOTECH_OLED_CARE_STRONG));
    CHECK(both.runs.size() == 1 && is_lines(both.runs[0]));
    CHECK(std::fabs(both.show.brightness - kStrongBrightness) < kNear);
    CHECK(shift_between(both.show.dest, plain.show.dest) == kStrongShift);

    const auto again = shown(fake, window, off);
    CHECK(again.runs.empty() && again.show.brightness == 1.0f);
    CHECK(shift_between(again.show.dest, plain.show.dest) == 0);
}

/** A line takes nine rows at 4K and five at 1080p, as a stream with the same filter draws it. */
void lines_follow_the_height() {
    test::FakeGpu fake;
    const auto on = filtered(MOTECH_CRT_ON, MOTECH_OLED_CARE_OFF);
    for (const auto &[window, rows] :
         {std::pair{sys::Size{3840, 2160}, 9}, std::pair{sys::Size{1920, 1080}, 5}}) {
        const auto lined = shown(fake, window, on);
        CHECK(lined.runs.size() == 1 && lined.runs[0].texture_height == rows);
        CHECK(lined.quads[0][0].v1 == float(window.h) / float(rows));
    }
}

/** An overlay of so many runs that holds so many quads in all. */
sys::OverlayFrame overlay_of(size_t runs, size_t quads) {
    sys::OverlayFrame frame;
    frame.design = {640, 480};
    frame.runs.resize(runs);
    for (sys::OverlayRun &run : frame.runs) {
        run.quads.resize(1);
    }
    frame.runs[0].quads.resize(quads - runs + 1);
    return frame;
}

/** The lines fit beside an overlay that takes the whole room, and a larger overlay gets more room.
 *  The lines lie over the runs of the game. */
void a_full_overlay_keeps_its_lines() {
    test::FakeGpu fake;
    const auto both = filtered(MOTECH_CRT_ON, MOTECH_OLED_CARE_STRONG);
    for (const auto &[runs, quads] : {std::pair{kRuns, kQuads}, std::pair{kRuns + 1, kQuads + 1}}) {
        const sys::OverlayFrame frame = overlay_of(runs, quads);
        const auto got = shown(fake, {1920, 1080}, both, &frame);
        CHECK(got.runs.size() == runs + 1 && is_lines(got.runs.back()));
        CHECK(!is_lines(got.runs.front()) && got.quads[0].size() == quads - runs + 1);
    }
}

/** One channel of a pixel after a row took its share of the light. */
int lit(uint32_t pixel, int shift, double light) {
    constexpr uint32_t kChannel = 0xFF;
    return int(std::lround(((pixel >> shift) & kChannel) * std::pow(light, 1.0 / kGamma)));
}

/** Each row on the software device keeps the light of the row rule, within one step of a channel.
 */
void pixels_follow_the_row_rule() {
    constexpr uint32_t kTarget = 9, kColor = 0xFF80C0F0u, kLines = 240, kDepth = 35;
    constexpr int kSide = 4, kHeight = 480, kWidth = 640;
    constexpr int kShifts[] = {0, 8, 16};
    test::SoftGpu soft;
    sys::GpuList list;
    list.create_target(kTarget, {kSide, kSide}, false);
    list.upload_target(kTarget, {0, 0, kSide, kSide}, {kSide, kSide},
                       std::vector<uint32_t>(size_t(kSide) * kSide, kColor));
    sys::gpu_enqueue(std::move(list));
    (void)sys::gpu_service(soft.api());
    sys::GpuDisplay display;
    display.target = kTarget;
    display.source = {0, 0, kSide, kSide};
    const sys::Rect column{kWidth / 2, 0, 1, kHeight};
    const auto plain = soft.show(display, {kWidth, kHeight}, column);
    CHECK(std::ranges::count(plain, kColor) == kHeight);
    const auto lined = soft.show(display, {kWidth, kHeight}, column,
                                 filtered(MOTECH_CRT_ON, MOTECH_OLED_CARE_OFF));
    const uint32_t rows = motech_crt_rows(kHeight, kLines);
    int wrong = 0;
    for (uint32_t row = 0; row < uint32_t(kHeight); ++row) {
        const double light = motech_crt_row_light(row, rows, kDepth);
        for (const int shift : kShifts) {
            wrong += std::abs(lit(lined[row], shift, 1.0) - lit(kColor, shift, light)) > 1;
        }
    }
    CHECK(wrong == 0 && lined[0] != lined[1] && lined[1] == kColor);
}
} // namespace

/** Runs every case. */
int main() {
    test_begin();
    options_reach_the_show();
    each_filter_has_its_own_switch();
    lines_follow_the_height();
    a_full_overlay_keeps_its_lines();
    pixels_follow_the_row_rule();
    return test_finish();
}
