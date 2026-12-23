// SPDX-License-Identifier: GPL-3.0-or-later
// Tests of the display read of the GS for the two modes the game uses, with the register values the
// game writes.
#include "dfs_check.h"
#include "fakes/fake_diagnostics.h"
#include "gs/gs_queue.h"
#include "gs/gs_state.h"
#include "shim.h"
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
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

static uint32_t c16(uint32_t r5, uint32_t g5, uint32_t b5) {
    return r5 | g5 << 5 | b5 << 10 | 1u << 15;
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
}

// Display sizes of any shape. Each one fills a million pixels, so the run mode sizes keeps them
// out of the main run and CTest runs them as a test of their own.
static void odd_display_sizes() {
    std::vector<uint32_t> px;
    int w, h;
    auto expand = [](unsigned v) { return (v << 3) | (v >> 2); };
    // Arbitrary display sizes come out of the display registers, with no table of modes. The size
    // is DW plus one over MAGH plus one by DH plus one over MAGV plus one, and the last pixel of
    // the last line lands at the end of the frame.
    gs_pmode = 0x02;
    gs_smode2 = 0;
    struct Shape {
        int width, height, fbw;
    };
    for (const Shape shape : {Shape{1337, 777, 21}, Shape{419, 1999, 7}}) {
        gs_dispfb[1] = (uint64_t(PSMCT16) << 15) | (uint64_t(shape.fbw) << 9);
        gs_display[1] = (uint64_t(shape.width - 1) << 32) | (uint64_t(shape.height - 1) << 44);
        gs_px_write(PSMCT16, 0, shape.fbw, shape.width - 1, shape.height - 1, c16(5, 17, 29));
        CHECK(gs_display_rgba(px, w, h));
        CHECK(w == shape.width && h == shape.height);
        CHECK(px.size() == size_t(shape.width) * size_t(shape.height));
        CHECK(px.back() == (0xff000000u | expand(5) | expand(17) << 8 | expand(29) << 16));
    }
    // A width past the display span is refused, not wrapped.
    gs_display[1] = uint64_t(4095) << 32 | uint64_t(776) << 44;
    CHECK(!gs_display_rgba(px, w, h));
    gs_pmode = 0;
    CHECK(!gs_display_rgba(px, w, h));
}

// The values of the game: circuit 2, 640 wide through MAGH 3, 448 high, 16 bit, FBW 10, interlaced.
static void interlaced_setup() {
    gs_pmode = 0x66;
    gs_smode2 = 3;
    gs_display[1] = 0x001bf9ff018322a4ull;
    gs_reg[R_SCISSOR_1] = 0x00df0000027f0000ull; // 640 by 224
}

// Mode one: two field buffers at FBP 0 and 0x28, and the display base flips in turn.
static void weave() {
    interlaced_setup();
    for (int y = 0; y < 224; ++y) {
        for (int x = 0; x < 640; ++x) {
            gs_px_write(PSMCT16, 0, 10, x, y, c16(31, 0, 0));         // buffer A is red
            gs_px_write(PSMCT16, 0x28 * 32, 10, x, y, c16(0, 31, 0)); // buffer B is green
        }
    }
    std::vector<uint32_t> px;
    int w, h;
    gs_dispfb[1] = 0x11400;
    CHECK(gs_display_rgba(px, w, h));
    gs_dispfb[1] = 0x11428;
    CHECK(gs_display_rgba(px, w, h));
    CHECK(w == 640 && h == 448);
    // the lower buffer on the even lines, the other on the odd lines
    CHECK((px[0] & 0xFF) == 0xFF && ((px[0] >> 8) & 0xFF) == 0);
    CHECK((px[640] & 0xFF) == 0 && ((px[640] >> 8) & 0xFF) == 0xFF);
    CHECK((px[2 * 640 + 5] & 0xFF) == 0xFF && (px[447 * 640 + 7] >> 8 & 0xFF) == 0xFF);
}

// Modes two and three: a frame of 448 lines with no weave, the scanout of one row and the 32 bit
// frame fast path.
static void frame() {
    interlaced_setup();
    std::vector<uint32_t> px;
    int w, h;
    gs_reg[R_SCISSOR_1] = 0x01bf0000027f0000ull;
    gs_reg[R_SCISSOR_2] = 0;
    for (int y = 0; y < 448; ++y)
        for (int x = 0; x < 640; ++x)
            gs_px_write(PSMCT16, 0x60 * 32, 10, x, y, c16(0, 0, y & 31));
    gs_dispfb[1] = 0x11000 | 0x60;
    CHECK(gs_display_rgba(px, w, h));
    CHECK(w == 640 && h == 448);
    CHECK(((px[3 * 640] >> 16) & 0xFF) == ((3 & 31) << 3 | (3 & 31) >> 2));
    CHECK(((px[300 * 640 + 9] >> 16) & 0xFF) == (((300 & 31) << 3) | ((300 & 31) >> 2)));
    // Capture the blue gradient from the other circuit before modifying it.
    gs_pmode = 0x01;
    gs_dispfb[0] = gs_dispfb[1];
    gs_display[0] = gs_display[1];
    CHECK(gs_display_rgba(px, w, h) && h == 448);
    // Each field queues its readout and the next one hands the finished frame to the renderer, so
    // the raster thread drains between fields.
    for (int frame = 0; frame < 4; ++frame) {
        ++g_fields;
        gs_vblank();
        dfs::gs::drain();
    }
    // Distinct channels and halfwords catch a swapped row or lane during scanout.
    for (int x = 0; x < 640; ++x)
        gs_px_write(PSMCT16, 0x60 * 32, 10, x, 7, c16(x & 31, (x >> 1) & 31, (x >> 3) & 31));
    CHECK(gs_display_rgba(px, w, h));
    auto expand = [](unsigned v) { return (v << 3) | (v >> 2); };
    for (int x = 0; x < 640; ++x)
        CHECK(px[7 * 640 + x] == (0xff000000u | expand(x & 31) | expand((x >> 1) & 31) << 8 |
                                  expand((x >> 3) & 31) << 16));
    // mode three: 32-bit frame readback fast path
    gs_px_write(PSMCT32, 0x80 * 32, 10, 17, 42, 0x80112233u);
    gs_pmode = 0x66;
    gs_dispfb[1] = 0x01400 | 0x80;
    CHECK(gs_display_rgba(px, w, h));
    CHECK(px[42 * 640 + 17] == 0xFF112233u);
}

// Mode four: XYOFFSET half-pixel parity tracks inverted buffer order and motion-adaptive bob. The
// readout reads the first lines of the two field buffers, so only those carry the colours.
static void bob() {
    interlaced_setup();
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 640; ++x) {
            gs_px_write(PSMCT16, 0, 10, x, y, c16(31, 0, 0));         // buffer A is red
            gs_px_write(PSMCT16, 0x28 * 32, 10, x, y, c16(0, 31, 0)); // buffer B is green
        }
    }
    std::vector<uint32_t> px;
    int w, h;
    gs_reg[R_SCISSOR_2] = 0;
    gs_reg[R_COLCLAMP] = 1;
    auto reg_write = [](int id, uint64_t val) {
        const uint64_t pkt[] = {(1ull << 60) | 0x8001ull, 0xEull, val, static_cast<uint64_t>(id)};
        gif_write(reinterpret_cast<const uint8_t *>(pkt), 2, 3);
        dfs::gs::drain();
    };
    auto draw_field_solid = [&](uint64_t fbp_page, uint64_t ofy_frac, uint32_t rgba) {
        reg_write(R_FRAME_1, fbp_page | (10ull << 16) | (uint64_t(PSMCT16) << 24));
        reg_write(R_XYOFFSET_1, (1728ull << 4) | (((1936ull << 4) + ofy_frac) << 32));
        reg_write(R_PRIM, 6);
        reg_write(R_RGBAQ, rgba);
        reg_write(R_XYZ2, (1728ull << 4) | ((1936ull << 4) << 16));
        reg_write(R_XYZ2, ((1728ull + 16) << 4) | (((1936ull + 16) << 4) << 16));
    };
    // Lower FBP (0) gets odd half-offset (+8 = green), upper FBP (0x28) gets even half-offset (+0 =
    // red).
    draw_field_solid(0x28, 0, 0x800000FFu);
    draw_field_solid(0x00, 8, 0x8000FF00u);
    gs_dispfb[1] = 0x11428;
    CHECK(gs_display_rgba(px, w, h));
    gs_dispfb[1] = 0x11400;
    CHECK(gs_display_rgba(px, w, h));
    gs_dispfb[1] = 0x11428;
    CHECK(gs_display_rgba(px, w, h));
    gs_dispfb[1] = 0x11400;
    CHECK(gs_display_rgba(px, w, h));
    CHECK((px[2 * 640 + 4] & 0xFF) == 0xFF && ((px[2 * 640 + 4] >> 8) & 0xFF) == 0);
    CHECK((px[3 * 640 + 4] & 0xFF) == 0 && ((px[3 * 640 + 4] >> 8) & 0xFF) == 0xFF);
    // Moving odd field to blue triggers vertical bob on interpolated even line with zero red comb.
    draw_field_solid(0x00, 8, 0x80FF0000u);
    gs_dispfb[1] = 0x11400;
    CHECK(gs_display_rgba(px, w, h));
    CHECK(((px[2 * 640 + 4] >> 16) & 0xFF) == 0xFF && (px[2 * 640 + 4] & 0xFF) == 0);
    CHECK(((px[3 * 640 + 4] >> 16) & 0xFF) == 0xFF && (px[3 * 640 + 4] & 0xFF) == 0);
    gs_pmode = 0;
    CHECK(!gs_display_rgba(px, w, h));
}

// Each mode takes a good part of the CPU budget, so CTest runs them as tests of their own with the
// mode on the command line. Without a mode, which is how the capture test runs it, every mode runs.
static int test_main(int argc, char **argv) {
    configure_capture(argc, argv);
    gs_init();
    const std::string_view mode = argc == 2 ? argv[1] : "";
    if (mode == "sizes") {
        odd_display_sizes();
    } else if (mode == "weave") {
        weave();
    } else if (mode == "frame") {
        frame();
    } else if (mode == "bob") {
        bob();
    } else {
        weave();
        frame();
        bob();
    }
    return 0;
}

int main(int argc, char **argv) {
    test_begin();
    const int status = test_main(argc, argv);
    return test_finish() != 0 ? 1 : status;
}
