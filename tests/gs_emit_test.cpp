// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU emit hook of the GS shim. GIF packets go through the raster queue, the decode hands each
// primitive to the renderer bridge, and a recording device replays what the bridge queued. The test
// reads the triangles and the pipeline of every draw: a sprite is two triangles shaded by its
// second vertex, strips and fans give one triangle per kick, UV and STQ coordinates reach the
// vertices, the scissor and the draw offset are applied, the TEST and ALPHA fields land in the
// pipeline, and the present marker publishes a display.
#include "dfs_check.h"
#include "fakes/fake_gpu.h"
#include "fakes/soft_gpu.h"
#include "gs/gs_queue.h"
#include "gs/gs_state.h"
#include "renderer/r_gs_gpu.h"
#include "renderer/r_native.h"
#include "shim.h"
#include "sys/sys_gpu.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

PS2Runtime *g_rt;
uint8_t *g_ram;
void shim_missing(const std::string &name) {
    std::fprintf(stderr, "Missing shim call %s\n", name.c_str());
    std::exit(1);
}
void k_intc_raise(int) {}
uint64_t k_vblank_count() {
    return 0;
}

namespace renderer = dfs::renderer;
namespace sys = dfs::sys;

namespace {
// The size of the target the cases draw into: ten pages of 64 pixels by 448 rows.
constexpr int kFrameWidth = 640, kFrameHeight = 448, kFramePages = 10;
// Where the cases put a texture, in 64 word blocks, and its size as powers of two.
constexpr int kTextureBlock = 0x1000, kTextureLog2Width = 5, kTextureLog2Height = 4;
// The PRIM bits the cases set.
constexpr uint64_t kPrimGouraud = 1 << 3, kPrimTexture = 1 << 4, kPrimBlend = 1 << 6,
                   kPrimFst = 1 << 8;
// The guest byte that stands for one in the vertex colors.
constexpr float kByteUnit = 128.0f;
// How close a float must be to its expected value.
constexpr float kEpsilon = 1e-4f;
// The corners of the one pixel quads of a point or a line, two triangles of three vertices.
constexpr size_t kQuadVertices = 6;

/** The draws of one field in order, each with the vertices it indexes. */
struct Field {
    std::vector<dfs::test::RecordedDraw> draws;
    std::vector<MoTechGpuVertex> vertices;
    sys::GpuDisplay display;
    int width = 0, height = 0;
    bool shown = false;
};

dfs::test::FakeGpu g_device;

/** Queues one register write through the GIF queue. */
void reg(int id, uint64_t value) {
    const uint64_t packet[] = {1ull << 60 | 0x8001, 0xE, value, static_cast<uint64_t>(id)};
    gif_write(reinterpret_cast<const uint8_t *>(packet), 2, 3);
}

/** Packs the position of a vertex write, in pixels. */
uint64_t xyz(float x, float y, uint32_t z = 0) {
    return static_cast<uint64_t>(x * 16) | static_cast<uint64_t>(y * 16) << 16 |
           static_cast<uint64_t>(z) << 32;
}

/** Writes the registers every case starts from. */
void begin_registers() {
    std::memset(gs_reg, 0, sizeof gs_reg);
    reg(R_FRAME_1, uint64_t(kFramePages) << 16);
    reg(R_ZBUF_1, 0x40 | 1ull << 32);
    reg(R_COLCLAMP, 1);
    reg(R_SCISSOR_1, uint64_t(kFrameWidth - 1) << 16 | uint64_t(kFrameHeight - 1) << 48);
    gs_pmode = 2;
    gs_smode2 = 0;
    gs_dispfb[1] = uint64_t(kFramePages) << 9;
    gs_display[1] = uint64_t(kFrameWidth - 1) << 32 | uint64_t(kFrameHeight - 1) << 44;
}

/** Forgets what the bridge and the device held and writes the starting registers. */
void begin() {
    dfs::gs::drain();
    renderer::gs_gpu_reset();
    sys::gpu_service(g_device.api());
    g_device.clear();
    begin_registers();
}

/** Ends the field with a present marker, takes the published display and replays the lists. */
Field finish() {
    Field field;
    dfs::gs::push_present(1);
    dfs::gs::drain();
    field.shown = dfs::gs::take_frame([&](const sys::GpuDisplay &display, int w, int h) {
        field.display = display;
        field.width = w;
        field.height = h;
    });
    sys::gpu_service(g_device.api());
    field.draws = g_device.draws();
    for (const auto &draw : field.draws) {
        field.vertices.insert(field.vertices.end(), draw.vertices.begin(), draw.vertices.end());
    }
    return field;
}

/** Compares two floats within the tolerance. */
bool near(float a, float b) {
    return std::fabs(a - b) < kEpsilon;
}

/** Tells whether a vertex has the color a guest byte quadruple gives. */
bool colored(const MoTechGpuVertex &v, float r, float g, float b, float a) {
    return near(v.r, r / kByteUnit) && near(v.g, g / kByteUnit) && near(v.b, b / kByteUnit) &&
           near(v.a, a / kByteUnit);
}

/** Tells whether a vertex sits at a pixel position. */
bool at(const MoTechGpuVertex &v, float x, float y) {
    return near(v.x, x) && near(v.y, y);
}

// A sprite is two triangles that take color from the second vertex and span the two corners.
void sprite_two_triangles() {
    begin();
    reg(R_PRIM, 6);
    reg(R_RGBAQ, 0x80102030);
    reg(R_XYZ2, xyz(10, 20, 100));
    reg(R_RGBAQ, 0x40FF8020);
    reg(R_XYZ2, xyz(30, 40, 200));
    const Field field = finish();
    CHECK(field.draws.size() == 1 && field.vertices.size() == kQuadVertices);
    float lo_x = 1e9f, hi_x = -1e9f, lo_y = 1e9f, hi_y = -1e9f;
    bool second_color = true;
    for (const auto &v : field.vertices) {
        lo_x = std::fmin(lo_x, v.x);
        hi_x = std::fmax(hi_x, v.x);
        lo_y = std::fmin(lo_y, v.y);
        hi_y = std::fmax(hi_y, v.y);
        second_color &= colored(v, 0x20, 0x80, 0xFF, 0x40) && near(v.w, 1.0f);
    }
    CHECK(near(lo_x, 10) && near(hi_x, 30) && near(lo_y, 20) && near(hi_y, 40));
    CHECK(second_color);
    CHECK(field.draws[0].pipeline.space == MOTECH_GPU_SPACE_TARGET &&
          !field.draws[0].pipeline.textured);
    CHECK(renderer::gs_gpu_counters().sprites == 1);
}

// A strip gives one triangle per kick after the second vertex, with gouraud colors per vertex or
// the color of the last vertex when flat.
void strip_gouraud_and_flat() {
    const float xs[5] = {0, 8, 0, 8, 0}, ys[5] = {0, 0, 8, 8, 16};
    for (const bool gouraud : {true, false}) {
        begin();
        reg(R_PRIM, 4 | (gouraud ? kPrimGouraud : 0));
        for (int i = 0; i < 5; ++i) {
            reg(R_RGBAQ, 0x80000000 | uint32_t(16 * (i + 1)));
            reg(R_XYZ2, xyz(xs[i], ys[i]));
        }
        const Field field = finish();
        CHECK(field.draws.size() == 3 && field.vertices.size() == 9);
        CHECK(renderer::gs_gpu_counters().triangles == 3);
        for (size_t tri = 0; tri < 3 && field.vertices.size() == 9; ++tri)
            for (size_t k = 0; k < 3; ++k) {
                const MoTechGpuVertex &v = field.vertices[tri * 3 + k];
                CHECK(at(v, xs[tri + k], ys[tri + k]));
                const size_t source = gouraud ? tri + k : tri + 2;
                CHECK(near(v.r, float(16 * (source + 1)) / kByteUnit));
            }
    }
}

// A fan keeps its first vertex and shifts the other two.
void fan_keeps_first_vertex() {
    begin();
    reg(R_PRIM, 5);
    const float xs[4] = {0, 16, 16, 0}, ys[4] = {0, 0, 16, 16};
    for (int i = 0; i < 4; ++i)
        reg(R_XYZ2, xyz(xs[i], ys[i]));
    const Field field = finish();
    CHECK(field.vertices.size() == 6);
    const int order[6] = {0, 1, 2, 0, 2, 3};
    for (size_t i = 0; i < 6 && field.vertices.size() == 6; ++i)
        CHECK(at(field.vertices[i], xs[order[i]], ys[order[i]]));
}

// A point and a line each become one quad of two triangles.
void point_and_line() {
    for (const int type : {0, 1}) {
        begin();
        reg(R_PRIM, uint64_t(type));
        reg(R_RGBAQ, 0x80FFFFFF);
        reg(R_XYZ2, xyz(20, 20));
        if (type == 1)
            reg(R_XYZ2, xyz(60, 20));
        const Field field = finish();
        CHECK(field.vertices.size() == kQuadVertices);
        CHECK(renderer::gs_gpu_counters().points_lines == 1);
    }
}

// The draw offset is removed from every vertex and the scissor reaches the pipeline.
void offset_and_scissor() {
    begin();
    reg(R_XYOFFSET_1, uint64_t(1608) | uint64_t(3208) << 32); // 100.5 and 200.5 pixels
    reg(R_SCISSOR_1, 8 | 120ull << 16 | 4ull << 32 | 100ull << 48);
    reg(R_PRIM, 3);
    reg(R_XYZ2, xyz(110, 220));
    reg(R_XYZ2, xyz(130, 220));
    reg(R_XYZ2, xyz(110, 240));
    const Field field = finish();
    CHECK(field.vertices.size() == 3 && field.draws.size() == 1);
    if (field.vertices.size() == 3 && field.draws.size() == 1) {
        CHECK(at(field.vertices[0], 9.5f, 19.5f) && at(field.vertices[1], 29.5f, 19.5f) &&
              at(field.vertices[2], 9.5f, 39.5f));
        const MoTechGpuRect s = field.draws[0].pipeline.scissor;
        CHECK(s.x == 8 && s.width == 113 && s.y == 4 && s.height == 97);
    }
}

// TEST, ALPHA, FBA and the fog flag land in the pipeline of the draw.
void test_and_alpha_fields() {
    begin();
    // ATE on with GEQUAL against 0x40, ZTE on with GEQUAL, source alpha over the destination.
    reg(R_TEST_1, 1 | 5ull << 1 | 0x40ull << 4 | 1ull << 16 | 2ull << 17);
    reg(R_ALPHA_1, 0 | 1ull << 2 | 0ull << 4 | 1ull << 6);
    reg(R_FBA_1, 1);
    reg(R_PRIM, 6 | kPrimBlend);
    reg(R_RGBAQ, 0x80808080);
    reg(R_XYZ2, xyz(10, 10, 5));
    reg(R_XYZ2, xyz(50, 50, 5));
    const Field field = finish();
    CHECK(!field.draws.empty());
    if (field.draws.empty())
        return;
    const MoTechGpuPipeline &p = field.draws[0].pipeline;
    CHECK(p.alpha_test && p.alpha_compare == MOTECH_GPU_COMPARE_GREATER_EQUAL &&
          near(p.alpha_reference, 0x40 / kByteUnit));
    CHECK(p.depth_test && p.depth_compare == MOTECH_GPU_COMPARE_GREATER_EQUAL);
    CHECK(p.blend.enabled && p.blend.equation == MOTECH_GPU_BLEND_ADD &&
          p.blend.source == MOTECH_GPU_FACTOR_SOURCE_ALPHA &&
          p.blend.destination == MOTECH_GPU_FACTOR_ONE_MINUS_SOURCE_ALPHA);
    CHECK(p.force_alpha);
}

// Texture coordinates reach the vertices: UV in texels over the texture size, ST and Q as written.
void texture_coordinates() {
    begin();
    renderer::registry_clear();
    for (int y = 0; y < (1 << kTextureLog2Height); ++y)
        for (int x = 0; x < (1 << kTextureLog2Width); ++x)
            gs_px_write({PSMCT32, kTextureBlock, 1}, x, y, 0xFF000000u | uint32_t(x * 8 + y));
    const uint64_t tex0 = uint64_t(kTextureBlock) | 1ull << 14 | uint64_t(PSMCT32) << 20 |
                          uint64_t(kTextureLog2Width) << 26 | uint64_t(kTextureLog2Height) << 30 |
                          1ull << 34;
    reg(R_TEX0_1, tex0);
    reg(R_PRIM, 6 | kPrimTexture | kPrimFst);
    reg(R_UV, 0);
    reg(R_XYZ2, xyz(0, 0));
    reg(R_UV, uint64_t(32 * 16) | uint64_t(16 * 16) << 16);
    reg(R_XYZ2, xyz(64, 32));
    Field field = finish();
    CHECK(field.vertices.size() == kQuadVertices && field.draws.size() == 1);
    if (field.vertices.size() == kQuadVertices && field.draws.size() == 1) {
        CHECK(field.draws[0].pipeline.textured &&
              field.draws[0].pipeline.sampler.texture != MOTECH_GPU_NO_NAME);
        const MoTechGpuVertex &top_left = field.vertices[0], &bottom_right = field.vertices[4];
        CHECK(near(top_left.s, 0) && near(top_left.t, 0));
        CHECK(near(bottom_right.s, 1) && near(bottom_right.t, 1) && near(bottom_right.q, 1));
    }
    // ST with Q: the three values pass through for the shader to divide.
    begin();
    reg(R_TEX0_1, tex0);
    reg(R_PRIM, 3 | kPrimTexture);
    const float s[3] = {0.25f, 0.75f, 0.5f}, t[3] = {0.5f, 0.125f, 1.0f}, q[3] = {1.0f, 2.0f, 4.0f};
    for (int i = 0; i < 3; ++i) {
        uint32_t sb, tb, qb;
        std::memcpy(&sb, &s[i], 4);
        std::memcpy(&tb, &t[i], 4);
        std::memcpy(&qb, &q[i], 4);
        reg(R_ST, uint64_t(sb) | uint64_t(tb) << 32);
        reg(R_RGBAQ, 0x80808080ull | uint64_t(qb) << 32);
        reg(R_XYZ2, xyz(float(i * 8), float(i * 4)));
    }
    field = finish();
    CHECK(field.vertices.size() == 3);
    for (size_t i = 0; i < 3 && field.vertices.size() == 3; ++i)
        CHECK(near(field.vertices[i].s, s[i]) && near(field.vertices[i].t, t[i]) &&
              near(field.vertices[i].q, q[i]));
}

// The present marker publishes the display: the target the bridge made, the rectangle the guest
// shows and the size it drew at, with the list that creates the target queued for the device.
void present_publishes_display() {
    begin();
    reg(R_PRIM, 6);
    reg(R_RGBAQ, 0x80808080);
    reg(R_XYZ2, xyz(10, 10));
    reg(R_XYZ2, xyz(20, 20));
    const Field field = finish();
    CHECK(field.shown);
    CHECK(field.display.target != MOTECH_GPU_NO_NAME);
    CHECK(field.display.source.x == 0 && field.display.source.y == 0 &&
          field.display.source.w == kFrameWidth && field.display.source.h == kFrameHeight);
    CHECK(field.width == kFrameWidth && field.height == kFrameHeight);
    bool created = false;
    for (const auto &command : g_device.of(MOTECH_GPU_CREATE_TARGET))
        created |= command.as.target.target == field.display.target &&
                   command.as.target.width == kFrameWidth;
    CHECK(created);
    // With the display circuit off nothing is published.
    begin();
    gs_pmode = 0;
    CHECK(!finish().shown);
}

// The game copies its Z buffer to memory to find which glows stand behind a wall: a local to host
// move of the PSMZ16 pages ZBUF names, read through the FIFO. The software device draws here, so
// the pixels are real.
void depth_reaches_the_guest() {
    static dfs::test::SoftGpu soft;
    static const auto serve = [] { (void)sys::gpu_service(soft.api()); };
    sys::set_gpu_wait_hook(serve);
    constexpr uint64_t kZPage = 0x50, kZ16 = 0x32;
    constexpr int kRead = 64, kHalfRead = kRead / 2;
    begin_registers();
    reg(R_ZBUF_1, kZPage | 2ull << 24);
    const auto wall = [](float right, uint32_t z, int ztst) {
        reg(R_TEST_1, 1ull << 16 | static_cast<uint64_t>(ztst) << 17);
        reg(R_PRIM, 6);
        reg(R_XYZ2, xyz(0, 0, z));
        reg(R_XYZ2, xyz(right, float(kRead), z));
    };
    // The walls cover the rows and columns the read asks for. The software device pays for every
    // pixel of a wall, so a larger one only costs processor time.
    const auto field = [&wall] {
        wall(float(kRead), 0, 1);
        wall(float(kHalfRead), 1234, 2);
        wall(float(kRead), 500, 2);
    };
    const auto read_back = [] {
        reg(R_BITBLTBUF, kZPage * 32 | uint64_t(kFramePages) << 16 | kZ16 << 24);
        reg(R_TRXPOS, 0);
        reg(R_TRXREG, uint64_t(kRead) | uint64_t(kRead) << 32);
        reg(R_TRXDIR, 1);
        std::vector<uint16_t> pixels(size_t(kRead) * size_t(kRead), 0x5555);
        gs_read_fifo(reinterpret_cast<uint8_t *>(pixels.data()),
                     uint32_t(pixels.size() * sizeof(uint16_t)));
        return pixels;
    };
    field();
    // The first read makes the view and answers nearest everywhere.
    const std::vector<uint16_t> first = read_back();
    CHECK(first.front() == 0xFFFF && first.back() == 0xFFFF);
    field();
    const std::vector<uint16_t> second = read_back();
    size_t wrong = 0;
    for (int y = 0; y < kRead; ++y) {
        for (int x = 0; x < kRead; ++x) {
            wrong += second[size_t(y * kRead + x)] != (x < kHalfRead ? 1234 : 500) ? 1u : 0u;
        }
    }
    CHECK(wrong == 0);
    CHECK(renderer::gs_gpu_counters().depth_reads == 1);
    dfs::gs::drain();
    renderer::gs_gpu_reset();
    serve();
    sys::set_gpu_wait_hook(nullptr);
}
} // namespace

int main() {
    test_begin();
    gs_init();
    depth_reaches_the_guest(); // first, while the recording device holds nothing
    sprite_two_triangles();
    strip_gouraud_and_flat();
    fan_keeps_first_vertex();
    point_and_line();
    offset_and_scissor();
    test_and_alpha_fields();
    texture_coordinates();
    present_publishes_display();
    return test_finish();
}
