// SPDX-License-Identifier: GPL-3.0-or-later
// The queue in front of the GPU device: lists that own what they carry, their order, readbacks that
// always wake, refusals with the words of the device, and the show a display and an overlay become.
#include "dfs_check.h"
#include "fakes/fake_gpu.h"
#include "fakes/soft_gpu.h"
#include <algorithm>
#include <array>
#include <string>
#include <utility>

extern "C" {
#include <motech/font.h>
}

using namespace dfs;

namespace {
constexpr uint32_t kTarget = 1;
constexpr uint32_t kRed = 0xFF0000FFu, kGreen = 0xFF00FF00u, kBlack = 0xFF000000u;
/** The device the enqueue hook serves at once, as the device thread would. */
const MoTechGpuApi *g_api = nullptr;

void serve() {
    (void)sys::gpu_service(*g_api);
}

/** Queues a target of one color. */
void queue_target(uint32_t name, sys::Size size, uint32_t color) {
    sys::GpuList list;
    list.create_target(name, size, false);
    MoTechGpuPassCommand pass{};
    pass.color = name;
    pass.clears_color = 1;
    pass.clear_color = color;
    list.pass(pass, {});
    sys::gpu_enqueue(std::move(list));
}

/** A list keeps its pixels and draws through moves, and leaves the queue in the order it came. */
void lists_own_and_keep_order() {
    test::FakeGpu fake;
    constexpr uint32_t kLists = 3;
    for (uint32_t i = 1; i <= kLists; ++i) {
        sys::GpuList list;
        list.create_target(i, {int(i), int(i)}, false);
        list.upload_target(i, {0, 0, int(i), int(i)}, {1, 1}, std::array{i * 7});
        sys::GpuList moved = std::move(list);
        sys::gpu_enqueue(std::move(moved));
    }
    CHECK(sys::gpu_pending() == kLists && sys::gpu_service(fake.api()) == kLists);
    CHECK(sys::gpu_pending() == 0 && fake.replays() == kLists);
    const auto uploads = fake.of(MOTECH_GPU_UPLOAD_TARGET);
    CHECK(uploads.size() == kLists);
    for (uint32_t i = 1; i <= uploads.size(); ++i) {
        CHECK(uploads[i - 1].as.upload.name == i && uploads[i - 1].pixels[0] == i * 7);
    }
}

/** Pixels come back as they went up, and a failure wakes the reader with an error. */
void readbacks() {
    test::SoftGpu soft;
    g_api = &soft.api();
    sys::set_gpu_enqueue_hook(serve);
    queue_target(kTarget, {8, 8}, kRed);
    sys::GpuList list;
    list.upload_target(kTarget, {2, 2, 2, 1}, {2, 1}, std::array{kGreen, kBlack});
    sys::gpu_enqueue(std::move(list));
    CHECK(
        (sys::gpu_readback(kTarget, {1, 2, 3, 1}) == std::vector<uint32_t>{kRed, kGreen, kBlack}));
    bool refused = false;
    try {
        (void)sys::gpu_readback(99, {0, 0, 1, 1});
    } catch (const std::runtime_error &e) {
        refused = std::string(e.what()).find("readback") != std::string::npos;
    }
    CHECK(refused);
    sys::set_gpu_enqueue_hook(nullptr);
    // A lost driver fails the service with the words of the device.
    test::FakeGpu lost;
    lost.break_down();
    queue_target(5, {1, 1}, kRed);
    bool told = false;
    try {
        (void)sys::gpu_service(lost.api());
    } catch (const std::runtime_error &e) {
        told = std::string(e.what()).find("the fake refused") != std::string::npos;
    }
    CHECK(told);
}

/** The presentation places, filters and dims the show, and the overlay goes along. */
void show_fields() {
    test::FakeGpu fake;
    sys::OverlayFrame frame;
    frame.design = {320, 240};
    frame.runs.resize(2); // the second run has no quads, so the device never sees it
    frame.runs[0].quads = {{1, 2, 3, 4, 0, 0, 0, 0, {1, 1, 1, 1}}};
    sys::GpuDisplay display;
    display.target = kTarget;
    display.source = {0, 0, 640, 448};
    display.parity = 1;
    display.other_field = 2;
    sys::gpu_show(fake.api(), display, {1337, 777}, {true, true, 51}, &frame);
    CHECK(fake.shows().size() == 1);
    const MoTechGpuShow &show = fake.shows()[0].show;
    const sys::Rect dest = sys::fit_output({1337, 777}, true);
    CHECK(show.dest.x == dest.x && show.dest.y == dest.y && show.dest.width == dest.w &&
          show.dest.height == dest.h);
    CHECK(show.linear == 1 && show.brightness == 0.2f && show.parity == 1 && show.other_field == 2);
    CHECK(show.design_width == 320 && show.overlay_count == 1);
    CHECK(fake.shows()[0].quads[0][0].height == 4.0f);
    // An output without pixels shows nothing.
    sys::gpu_show(fake.api(), display, {0, 0}, {}, nullptr);
    CHECK(fake.shows().size() == 1 && !sys::gpu_time(fake.api()));
}

/** A display from before a change of the Render Scale still shows all of its target. */
void stale_display() {
    test::FakeGpu fake;
    queue_target(kTarget, {640, 448}, kRed);
    (void)sys::gpu_service(fake.api());
    sys::GpuDisplay display;
    display.target = kTarget;
    display.source = {64, 0, 512, 448};
    display.target_width = 640;
    sys::GpuList smaller;
    smaller.resize_target(kTarget, {320, 224});
    sys::gpu_enqueue(std::move(smaller));
    (void)sys::gpu_service(fake.api());
    sys::gpu_show(fake.api(), display, {640, 448}, {}, nullptr);
    const MoTechGpuRect now = fake.shows()[0].show.source;
    CHECK(now.x == 32 && now.y == 0 && now.width == 256 && now.height == 224);
    // The two widths are rounded, so the height can come out one row past the target. It never
    // does.
    display.source = {0, 0, 10, 100};
    display.target_width = 10;
    sys::GpuList odd;
    odd.resize_target(kTarget, {109, 1000});
    sys::gpu_enqueue(std::move(odd));
    (void)sys::gpu_service(fake.api());
    sys::gpu_show(fake.api(), display, {640, 448}, {}, nullptr);
    const MoTechGpuRect inside = fake.shows()[1].show.source;
    CHECK(inside.width == 109 && inside.height == 1000);
}

/** The largest target of a device is known once the device is, and at every service after that. */
void limits_are_noted() {
    test::FakeGpu small(4096), large(32768);
    sys::gpu_note_limits(small.api());
    CHECK(sys::gpu_surface_side() == 4096);
    (void)sys::gpu_service(large.api());
    CHECK(sys::gpu_surface_side() == 32768);
}

/** The picture on screen: brightness dims it, the overlay blends over it, and a texture that the
 *  device holds needs no texels. */
void pixels_on_screen() {
    test::SoftGpu soft;
    queue_target(kTarget, {16, 16}, 0xFF604020u);
    (void)sys::gpu_service(soft.api());
    sys::GpuDisplay display;
    display.target = kTarget;
    display.source = {0, 0, 16, 9};
    CHECK(soft.show(display, {16, 9})[5] == 0xFF604020u);
    sys::Presentation dim;
    dim.brightness = 0;
    CHECK(soft.show(display, {16, 9}, dim)[5] == kBlack);
    const uint32_t texels[4] = {0xFFFFFFFFu, 0x00FFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
    sys::OverlayFrame frame;
    frame.design = {16, 9};
    frame.runs.resize(2);
    frame.runs[0].quads = {{2, 2, 6, 6, 0, 0, 0, 0, {1, 0, 0, 1}}};
    frame.runs[1].key = 1;
    frame.runs[1].texture_size = {2, 2};
    frame.runs[1].texels = texels;
    frame.runs[1].quads = {{0, 0, 2, 2, 0, 0, 1, 1, {0.5f, 0.25f, 1, 1}}};
    const auto first = soft.show(display, {16, 9}, {}, &frame);
    CHECK(first[2 * 16 + 2] == kRed && first[7 * 16 + 7] == kRed);
    CHECK(first[8 * 16 + 8] == 0xFF604020u && first[0] == 0xFFFF4080u && first[1] == 0xFF604020u);
    frame.runs[1].texels = nullptr;
    CHECK(soft.show(display, {16, 9}, {}, &frame) == first);
}

/** Eight overlapping sprites of one blend with a depth test and write, recorded once as a draw for
 *  each and once as one draw over the same vertices. */
void queue_run(uint32_t name, bool joined) {
    constexpr uint32_t kSprites = 8, kCorners = 6;
    std::vector<MoTechGpuVertex> vertices;
    for (uint32_t i = 0; i < kSprites; ++i) {
        const float a = float(i * 3), b = a + 9, z = float(1 + (i * 5) % 7) / 8.0f;
        const float red = float(i) / 8.0f;
        for (const auto &[x, y] : {std::pair{a, a}, std::pair{b, a}, std::pair{a, b},
                                   std::pair{b, a}, std::pair{b, b}, std::pair{a, b}}) {
            vertices.push_back({x, y, z, 1, 0, 0, 1, red, 1 - red, 0.5f, 0.5f, 1, 0, 0});
        }
    }
    MoTechGpuPipeline p{};
    p.space = MOTECH_GPU_SPACE_TARGET;
    p.one = 1;
    p.blend = {1,
               MOTECH_GPU_BLEND_ADD,
               MOTECH_GPU_FACTOR_SOURCE_ALPHA,
               MOTECH_GPU_FACTOR_ONE_MINUS_SOURCE_ALPHA,
               0,
               1};
    p.alpha_compare = MOTECH_GPU_COMPARE_ALWAYS;
    p.depth_test = p.depth_write = 1;
    p.depth_compare = MOTECH_GPU_COMPARE_GREATER_EQUAL;
    p.color_mask = 15;
    sys::GpuList list;
    list.create_target(name, {32, 32}, true);
    const uint32_t first = list.add_vertices(vertices);
    std::vector<MoTechGpuDraw> draws;
    if (joined) {
        draws.push_back({p, first, kSprites * kCorners});
    } else {
        for (uint32_t i = 0; i < kSprites; ++i) {
            draws.push_back({p, first + i * kCorners, kCorners});
        }
    }
    MoTechGpuPassCommand pass{};
    pass.color = pass.depth = name;
    pass.clears_color = pass.clears_depth = 1;
    pass.clear_color = kBlack;
    list.pass(pass, std::move(draws));
    sys::gpu_enqueue(std::move(list));
}

/** A joined run draws the pixels of the unjoined one, on the target and in outputs no display has,
 *  and both count as the one GL call the backend makes. */
void joined_runs_match() {
    test::SoftGpu soft;
    g_api = &soft.api();
    sys::set_gpu_enqueue_hook(serve);
    const sys::GpuCounters start = sys::gpu_counters();
    queue_run(11, false);
    const sys::GpuCounters apart = sys::gpu_counters();
    queue_run(12, true);
    const sys::GpuCounters together = sys::gpu_counters();
    CHECK(apart.draw_calls - start.draw_calls == 1 && together.draw_calls - apart.draw_calls == 1);
    CHECK(apart.vertices - start.vertices == 48 && together.vertices - apart.vertices == 48);
    CHECK(apart.passes - start.passes == 1 && apart.state_changes - start.state_changes == 1);
    CHECK(sys::gpu_has_target(11) && !sys::gpu_has_target(13));
    const auto unjoined = sys::gpu_readback(11, {0, 0, 32, 32});
    CHECK(unjoined == sys::gpu_readback(12, {0, 0, 32, 32}));
    CHECK(std::count(unjoined.begin(), unjoined.end(), kBlack) < 32 * 32 - 200);
    sys::set_gpu_enqueue_hook(nullptr);
    sys::GpuDisplay a, b;
    a.target = 11;
    b.target = 12;
    a.source = b.source = {0, 0, 32, 32};
    for (const sys::Size out : {sys::Size{20000, 10984}, {1337, 777}, {419, 1999}}) {
        const sys::Rect part{out.w / 3, out.h / 3, 64, 64};
        CHECK(soft.show(a, out, part) == soft.show(b, out, part));
    }
}

/** A difference in anything the backend reads ends the call, and nothing it skips does. */
void calls_follow_the_pipeline() {
    MoTechGpuPipeline p{};
    MoTechGpuPipeline other = p;
    other.sampler.texture = 9; // not read without a texture
    CHECK(sys::gpu_same_pipeline(p, other));
    other.textured = 1;
    CHECK(!sys::gpu_same_pipeline(p, other));
    other = p;
    other.depth_write = 1;
    const MoTechGpuDraw run[] = {{p, 0, 3}, {p, 3, 3}, {other, 6, 3}, {p, 9, 3}, {p, 15, 3}};
    CHECK(sys::gpu_call_count(run) == 4);
    // A draw of a static mesh is a call of its own, though its range follows that of the one
    // before.
    const MoTechGpuPlacement at{}, beside{};
    MoTechGpuPipeline placed = p, moved = p;
    placed.placement = &at;
    moved.placement = &beside;
    CHECK(!sys::gpu_same_pipeline(placed, p) && !sys::gpu_same_pipeline(placed, moved));
    const MoTechGpuDraw meshes[] = {{p, 0, 3}, {placed, 3, 3}, {placed, 6, 3}, {moved, 9, 3}};
    CHECK(sys::gpu_call_count(meshes) == 4);
}

/** Text keeps a sharp edge at every size: more ink than edge, on a picture of any size. */
void text_is_sharp() {
    std::vector<uint32_t> texels(size_t(MOTECH_FONT_ATLAS_W) * MOTECH_FONT_ATLAS_H);
    for (size_t i = 0; i < texels.size(); ++i) {
        texels[i] = 0x00FFFFFFu | uint32_t(motech_font_atlas()[i]) << 24;
    }
    test::SoftGpu soft;
    for (const float em : {40.0f, 90.0f}) {
        const sys::Size size{int(em) * 3, int(em) * 2};
        MoTechFontQuad placed[4]{};
        size_t count = 0;
        CHECK(motech_font_layout("Rg8", {em, em / 4, em * 1.4f}, placed, 4, &count) == MOTECH_OK);
        sys::OverlayFrame frame;
        frame.design = size;
        frame.runs.resize(1);
        sys::OverlayRun &run = frame.runs[0];
        run.key = 7;
        run.texture_size = {int(MOTECH_FONT_ATLAS_W), int(MOTECH_FONT_ATLAS_H)};
        run.texels = texels.data();
        run.linear = true;
        run.field_spread = float(MOTECH_FONT_SDF_SPREAD);
        for (size_t i = 0; i < count; ++i) {
            const MoTechFontQuad &q = placed[i];
            run.quads.push_back(
                {q.x0, q.y0, q.x1 - q.x0, q.y1 - q.y0, q.u0, q.v0, q.u1, q.v1, {1, 1, 1, 1}});
        }
        size_t ink = 0, edge = 0;
        for (const uint32_t pixel : soft.show({}, size, {}, &frame)) {
            ink += pixel == 0xFFFFFFFFu ? 1 : 0;
            edge += pixel != 0xFFFFFFFFu && pixel != kBlack ? 1 : 0;
        }
        CHECK(ink > size_t(em * em) / 8 && edge > 0 && edge < ink);
    }
}
} // namespace

int main() {
    test_begin();
    lists_own_and_keep_order();
    readbacks();
    show_fields();
    stale_display();
    limits_are_noted();
    pixels_on_screen();
    text_is_sharp();
    joined_runs_match();
    calls_follow_the_pipeline();
    return test_finish();
}
