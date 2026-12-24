// SPDX-License-Identifier: GPL-3.0-or-later
// Tests of the display decode of the GS for the modes the game uses, with the register values the
// game writes, and of the field the bridge shows for them. With a capture folder on the command
// line the run saves frames the way the real binary does, and the capture test reads them back.
#include "dfs_check.h"
#include "fakes/fake_diagnostics.h"
#include "fakes/fake_gpu.h"
#include "gs/gs_queue.h"
#include "gs/gs_state.h"
#include "renderer/r_gs_gpu.h"
#include "shim.h"
#include "sys/sys_gpu.h"
#include "sys/sys_headless.h"
#include "sys/sys_presenter.h"
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

// the parts of the machine the GS code calls
PS2Runtime *g_rt;
uint8_t *g_ram;
void shim_missing(const std::string &w) {
    std::printf("missing %s\n", w.c_str());
    std::exit(1);
}
void k_intc_raise(int) {}
static uint64_t g_fields; // the fields the test has shown, which the kernel counts in the machine
uint64_t k_vblank_count() {
    return g_fields;
}

namespace renderer = dfs::renderer;
namespace sys = dfs::sys;

// The values of the game: circuit 2, 640 wide through MAGH 3, 448 high, 16 bit, FBW 10, interlaced.
static constexpr uint64_t kGameDisplay = 0x001bf9ff018322a4ull;
// The scissors of one field of 640 by 224 and of a whole frame of 640 by 448.
static constexpr uint64_t kFieldScissor = 0x00df0000027f0000ull;
static constexpr uint64_t kFrameScissor = 0x01bf0000027f0000ull;
// DISPFB of the 16 bit frame buffers of the game: FBW 10 and PSM 16, with the base page in the low
// bits.
static constexpr uint64_t kDispfb16 = 0x11400;
// The base pages of the two field buffers and of the frame buffer of the gradient.
static constexpr uint64_t kLowPage = 0x00, kHighPage = 0x28, kGradientPage = 0x60;
// The rows of the frame the gradient fills, and the width of the game frame.
static constexpr int kGameWidth = 640, kGameRows = 448;
// The rows of the gradient a unit run draws. A run that saves frames draws every row.
static constexpr int kGradientUnitRows = 16;
static int g_gradient_rows = kGradientUnitRows;

// The device that serves the lists the bridge queues. The fake keeps the unit run free of pixels
// and the soft device draws them when the run saves frames.
static dfs::test::FakeGpu g_fake;
static sys::HeadlessPresenter g_screen;
static const MoTechGpuApi *g_device = &g_fake.api();

/** The wait hook of the producer: replays whatever the bridge queued on the device of the run. */
static void serve_device() {
    sys::gpu_service(*g_device);
}

static void reg(int id, uint64_t val) {
    const uint64_t pkt[] = {(1ull << 60) | 0x8001ull, 0xEull, val, static_cast<uint64_t>(id)};
    gif_write(reinterpret_cast<const uint8_t *>(pkt), 2, 3);
    dfs::gs::drain();
}

static uint32_t expand5(uint32_t v) {
    return (v << 3) | (v >> 2);
}

// With a capture folder, a capture interval and a capture count on the command line the run saves
// frames the way the real binary does, and the capture test reads them back.
static void configure_capture(int argc, char **argv) {
    if (argc != 4)
        return;
    test_disarm(); // saving the frames costs more than the unit budget, so the capture test owns it
    auto &diag = dfs::sys::fake_diagnostics();
    diag.capture_dir = argv[1];
    diag.capture_every = static_cast<uint32_t>(std::strtoul(argv[2], nullptr, 10));
    diag.capture_max = static_cast<uint32_t>(std::strtoul(argv[3], nullptr, 10));
    g_gradient_rows = kGameRows;
}

// Fills one frame buffer with a flat color through one sprite, the way the game clears a field.
static void draw_solid(uint64_t frame, uint64_t scissor, uint64_t offset, uint32_t rgba, int rows) {
    reg(R_FRAME_1, frame);
    reg(R_SCISSOR_1, scissor);
    reg(R_XYOFFSET_1, offset);
    reg(R_PRIM, 6);
    reg(R_RGBAQ, rgba);
    reg(R_XYZ2, (1728ull << 4) | ((1936ull << 4) << 16));
    reg(R_XYZ2, ((1728ull + 16) << 4) | (((1936ull + uint64_t(rows)) << 4) << 16));
}

// The game frame buffer of 16 bit with a blue gradient of one row per step, drawn row by row.
static void draw_gradient() {
    reg(R_FRAME_1, kGradientPage | (10ull << 16) | (uint64_t(PSMCT16) << 24));
    reg(R_SCISSOR_1, kFrameScissor);
    reg(R_ZBUF_1, 1ull << 32);
    reg(R_XYOFFSET_1, 0);
    reg(R_PRIM, 6);
    for (int y = 0; y < g_gradient_rows; ++y) {
        reg(R_RGBAQ, 0x80000000u | (expand5(uint32_t(y) & 31) << 16));
        reg(R_XYZ2, uint64_t(y) << 20);
        reg(R_XYZ2, (uint64_t(kGameWidth) << 4) | (uint64_t(y + 1) << 20));
    }
}

// Display sizes of any shape. Each one is a target of a million pixels or more, so the run mode
// sizes keeps them out of the main run and CTest runs them as a test of their own.
static void odd_display_sizes() {
    renderer::GsDisplay d;
    // Arbitrary display sizes come out of the display registers, with no table of modes. The size
    // is DW plus one over MAGH plus one by DH plus one over MAGV plus one, and the bridge shows
    // that rectangle of a target as wide as its pages.
    gs_pmode = 0x02;
    gs_smode2 = 0;
    struct Shape {
        int width, height, fbw;
    };
    for (const Shape shape : {Shape{1337, 777, 21}, Shape{419, 1999, 7}}) {
        gs_dispfb[1] = (uint64_t(PSMCT16) << 15) | (uint64_t(shape.fbw) << 9);
        gs_display[1] = (uint64_t(shape.width - 1) << 32) | (uint64_t(shape.height - 1) << 44);
        CHECK(gs_display_decode(d));
        CHECK(d.width == shape.width && d.height == shape.height && d.fbw == uint32_t(shape.fbw));
        CHECK(!d.fields && d.x == 0 && d.y == 0 && d.psm == PSMCT16);
        for (const int percent : {100, 200}) {
            const sys::Rect source = renderer::display_source(d, sys::percent_scale(percent));
            CHECK(source.w == shape.width * percent / 100 &&
                  source.h == shape.height * percent / 100);
        }
        renderer::gs_gpu_reset();
        sys::gpu_service(g_fake.api());
        sys::GpuDisplay shown;
        dfs::gs::drain();
        CHECK(renderer::gs_gpu_present(d, shown));
        sys::gpu_service(g_fake.api());
        const MoTechGpuRect target = g_fake.size_of(shown.target);
        CHECK(target.width == shape.fbw * 64 && target.height >= shape.height);
        CHECK(shown.source.w == shape.width && shown.source.h == shape.height);
    }
    // A width past the display span is refused, not wrapped.
    gs_display[1] = uint64_t(4095) << 32 | uint64_t(776) << 44;
    CHECK(!gs_display_decode(d));
    gs_pmode = 0;
    CHECK(!gs_display_decode(d));
}

// The fields of the game: two buffers shown in turn, each half the frame, with the parity of the
// field they hold from the base order or from the offset the draws recorded.
static void game_fields() {
    renderer::GsDisplay d;
    gs_pmode = 0x66;
    gs_smode2 = 3;
    gs_display[1] = kGameDisplay;
    reg(R_SCISSOR_1, kFieldScissor);
    gs_dispfb[1] = kDispfb16 | kLowPage;
    CHECK(gs_display_decode(d));
    CHECK(d.fields && d.width == kGameWidth && d.height == kGameRows / 2 && d.parity == 0);
    CHECK(d.fbw == 10 && d.psm == PSMCT16 && d.fbp == kLowPage * 32);
    gs_dispfb[1] = kDispfb16 | kHighPage;
    CHECK(gs_display_decode(d));
    CHECK(d.fields && d.parity == 1 && d.fbp == kHighPage * 32);
    // A draw offset with a half pixel in Y names the field a buffer holds, whatever the base order.
    draw_solid(kHighPage | (10ull << 16) | (uint64_t(PSMCT16) << 24), kFieldScissor,
               (1728ull << 4) | ((1936ull << 4) << 32), 0x800000FFu, 16);
    draw_solid(kLowPage | (10ull << 16) | (uint64_t(PSMCT16) << 24), kFieldScissor,
               (1728ull << 4) | (((1936ull << 4) + 8) << 32), 0x8000FF00u, 16);
    gs_dispfb[1] = kDispfb16 | kHighPage;
    CHECK(gs_display_decode(d) && d.parity == 0);
    gs_dispfb[1] = kDispfb16 | kLowPage;
    CHECK(gs_display_decode(d) && d.parity == 1);
    // The frame of a whole 448 lines is not a field.
    reg(R_SCISSOR_1, kFrameScissor);
    reg(R_SCISSOR_2, 0);
    gs_dispfb[1] = kDispfb16 | kGradientPage;
    CHECK(gs_display_decode(d));
    CHECK(!d.fields && d.height == kGameRows && d.parity == 0);
    // A 32 bit buffer is read as 32 bit.
    gs_dispfb[1] = 0x01400 | 0x80;
    CHECK(gs_display_decode(d) && d.psm == PSMCT32);
}

static int test_main(int argc, char **argv) {
    configure_capture(argc, argv);
    sys::set_gpu_wait_hook(serve_device);
    gs_init();
    if (argc == 2 && std::string_view(argv[1]) == "sizes") {
        odd_display_sizes();
        return 0;
    }
    // The renderer presents each field on the headless canvas, which replays the lists on its soft
    // device, and a capture reads the display back from the same device.
    g_device = &g_screen.device();
    sys::install_presenter(&g_screen);
    game_fields();
    // The frame of the game with a gradient goes through the bridge: each field queues its present
    // marker and the next one hands the finished display to the renderer, so the raster thread
    // drains between fields.
    gs_pmode = 0x01;
    gs_smode2 = 3;
    gs_display[0] = kGameDisplay;
    gs_dispfb[0] = kDispfb16 | kGradientPage;
    draw_gradient();
    const uint64_t lists = renderer::gs_gpu_counters().lists;
    for (int frame = 0; frame < 3; ++frame) {
        ++g_fields;
        gs_vblank();
        dfs::gs::drain();
    }
    CHECK(renderer::gs_gpu_counters().lists > lists);
    gs_pmode = 0;
    renderer::GsDisplay d;
    CHECK(!gs_display_decode(d));
    return 0;
}

int main(int argc, char **argv) {
    test_begin();
    const int status = test_main(argc, argv);
    return test_finish() != 0 ? 1 : status;
}
