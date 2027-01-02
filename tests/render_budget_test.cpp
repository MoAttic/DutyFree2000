// SPDX-License-Identifier: GPL-3.0-or-later
// What one frame of play sends to the driver, held to a budget: the fixed scene of the Tiny
// benchmark, with its fog, on the software device. It needs a profile build, which counts. A change
// that splits the batches, reads the picture back, uploads a texture in play or draws more geometry
// fails here. The clocks are made up, and no window, disc or GPU is used.
#include "dfs_check.h"
#include "tools/df_tiny_bench.h"
#include <cstdio>
extern "C" {
#include <motech/frame_budget.h>
#include <tiny_clock.h>
}

namespace {
/** The batches of the scene: the hall, the figures, the sparks and the letters. */
constexpr uint64_t kDraws = 4;
/** One pass that clears the color and the depth. */
constexpr uint64_t kPasses = 1, kClears = 2;
/** One frame that enters play and two full ones. Each case is a unit test of its own. */
constexpr uint32_t kFrames = 3;
constexpr int kWidth = 160, kHeight = 112, kScalePercent = 25;

MoTechFrameMeter *g_meter = nullptr;
uint64_t g_triangles = 0;

uint64_t no_time() {
    return 0;
}

/** The harness reads the clock before and after each draw, and the scene once when the frame is
 *  shown. The second read follows the first frame and enters play, so the textures of that frame
 *  count for no frame. */
uint64_t enter_play() {
    static uint64_t reads = 0;
    if (++reads == 2) {
        motech_frame_meter_play(g_meter, true);
    }
    return reads;
}

/** Draws the scene under a budget and returns what the meter judged. */
int judge(const MoTechFrameCost &budget, MoTechFrameReport &report) {
    const MoTechFrameMeterConfig config = {.table = MOTECH_TABLE_HEADER(MoTechFrameMeterConfig),
                                           .budget = budget,
                                           .wall_ns = no_time,
                                           .cpu_ns = no_time};
    CHECK(motech_frame_meter_create(&config, &g_meter) == MOTECH_OK);
    CHECK(motech_profile_bind(motech_frame_meter_api(g_meter)) == MOTECH_OK);
    df::TinyBench bench;
    bench.frames = kFrames;
    bench.warm_frames = 1;
    bench.output = {kWidth, kHeight};
    bench.scale_percent = kScalePercent;
    bench.threads = 1;
    const MoTechTinyClock clock{};
    MoTechTinyHost host = motech_tiny_clock_host(&clock);
    host.now_ns = enter_play;
    g_triangles = df::run_tiny_bench(bench, host).triangles;
    const int status = motech_frame_meter_result(g_meter, &report);
    CHECK(motech_profile_unbind(motech_frame_meter_api(g_meter)) == MOTECH_OK);
    motech_frame_meter_destroy(g_meter);
    g_meter = nullptr;
    return status;
}

/** The most that a frame of the scene may send. */
MoTechFrameCost scene_budget() {
    MoTechFrameCost budget = motech_frame_budget_unlimited();
    budget.of[MOTECH_PROFILE_DRAWS] = kDraws;
    budget.of[MOTECH_PROFILE_PASSES] = kPasses;
    budget.of[MOTECH_PROFILE_CLEARS] = kClears;
    budget.of[MOTECH_PROFILE_PIPELINE_CHANGES] = kDraws;
    budget.of[MOTECH_PROFILE_PIPELINE_CREATES] = 0;
    budget.of[MOTECH_PROFILE_READBACKS] = 0;
    budget.of[MOTECH_PROFILE_TEXTURE_BYTES] = 0;
    return budget;
}

void a_frame_of_play_keeps_to_its_budget() {
    MoTechFrameReport report{};
    const int status = judge(scene_budget(), report);
    char line[512] = "";
    CHECK(motech_frame_report_text(&report, line, sizeof line) == MOTECH_OK);
    std::printf("render budget: %s\n", line);
    std::printf("render peak: triangles=%llu draws=%llu vertices=%llu passes=%llu clears=%llu\n",
                static_cast<unsigned long long>(g_triangles),
                static_cast<unsigned long long>(report.peak.of[MOTECH_PROFILE_DRAWS]),
                static_cast<unsigned long long>(report.peak.of[MOTECH_PROFILE_VERTICES]),
                static_cast<unsigned long long>(report.peak.of[MOTECH_PROFILE_PASSES]),
                static_cast<unsigned long long>(report.peak.of[MOTECH_PROFILE_CLEARS]));
    CHECK(status == MOTECH_OK);
    // A renderer that counts nothing would pass every limit, so the counts must be there.
    CHECK(report.frames >= kFrames - 2);
    CHECK(report.peak.of[MOTECH_PROFILE_DRAWS] == kDraws);
    CHECK(report.peak.of[MOTECH_PROFILE_PASSES] == kPasses);
    CHECK(report.peak.of[MOTECH_PROFILE_VERTICES] == g_triangles * 3);
}

void a_frame_over_its_budget_fails() {
    MoTechFrameCost budget = scene_budget();
    budget.of[MOTECH_PROFILE_DRAWS] = kDraws - 1;
    MoTechFrameReport report{};
    CHECK(judge(budget, report) == MOTECH_ERR_FULL);
    CHECK((report.over & (1u << MOTECH_PROFILE_DRAWS)) != 0);
}
} // namespace

/** Runs the case that the argument names: play or over. */
int main(int argc, char **argv) {
    const std::string_view name = argc == 2 ? argv[1] : "";
    test_begin();
    if (name == "play") {
        a_frame_of_play_keeps_to_its_budget();
    } else if (name == "over") {
        a_frame_over_its_budget_fails();
    } else {
        CHECK(!"the case is play or over");
    }
    return test_finish();
}
