// SPDX-License-Identifier: GPL-3.0-or-later
// Native 3D meshes through the GS packet id seam: content deduplication, growth with no fixed
// count, perspective clipping, culling, depth against guest draws, texture and blend modes and
// interpolated poses from sys_interp.h.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "gs/gs_state.h"
#include "renderer/r_native.h"
#include "shim.h"
#include "sys/sys_interp.h"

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

extern uint64_t gs_native_draws, gs_native_missed, gs_native_pixels;

using namespace dfs::renderer;

static int failures;
#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            ++failures;                                                                            \
            std::fprintf(stderr, "Line %d failed: %s\n", __LINE__, #expr);                         \
        }                                                                                          \
    } while (0)

static void reg(int id, uint64_t value) {
    const uint64_t packet[] = {1ull << 60 | 0x8001, 0xE, value, static_cast<uint64_t>(id)};
    gif_write(reinterpret_cast<const uint8_t *>(packet), 2, 3);
}

struct Step {
    bool native;
    int reg;
    uint64_t value;
};

static void play(const std::vector<Step> &steps) {
    for (const Step &s : steps) {
        if (s.native) {
            uint64_t packet[4];
            gs_native_packet(s.value, packet);
            gif_write(reinterpret_cast<const uint8_t *>(packet), 2, 3);
        } else {
            reg(s.reg, s.value);
        }
    }
}

// A 128 by 128 frame and a 32 bit depth buffer the guest and the native draws share.
static void target() {
    std::memset(gs_reg, 0, sizeof gs_reg);
    std::memset(gs_vram, 0, 4 * 1024 * 1024);
    gs_vram_mark_all();
    reg(R_FRAME_1, 2ull << 16);
    reg(R_ZBUF_1, 0x40);
    reg(R_COLCLAMP, 1);
    reg(R_SCISSOR_1, 127ull << 16 | 127ull << 48);
}

static void guest_sprite(std::vector<Step> &steps, int x, int y, int w, int h, uint32_t rgba,
                         uint32_t z = 0) {
    steps.push_back({false, R_PRIM, 6});
    steps.push_back({false, R_RGBAQ, rgba | 0x80000000u});
    steps.push_back({false, R_XYZ2, uint64_t(x * 16) | uint64_t(y * 16) << 16 | uint64_t(z) << 32});
    steps.push_back(
        {false, R_XYZ2, uint64_t(x + w) * 16 | uint64_t(y + h) * 16 << 16 | uint64_t(z) << 32});
}

// Guest depth test: 1 always passes and writes, 2 passes when Z is greater or equal.
static void guest_ztest(std::vector<Step> &steps, int mode) {
    steps.push_back({false, R_TEST_1, 1ull << 16 | uint64_t(mode) << 17});
}

static uint32_t pixel(int x, int y) {
    return gs_px_read(PSMCT32, 0, 2, x, y) & 0xFFFFFFu;
}

static uint32_t frame_hash() {
    uint32_t hash = 2166136261u;
    for (int y = 0; y < 128; ++y)
        for (int x = 0; x < 128; ++x)
            hash = (hash ^ gs_px_read(PSMCT32, 0, 2, x, y)) * 16777619u;
    return hash;
}

static bool near_channel(uint32_t px, int shift, int expect, int tolerance) {
    return std::abs(int((px >> shift) & 255) - expect) <= tolerance;
}

static void multiply(const float *a, const float *b, float *out) {
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col) {
            float s = 0;
            for (int k = 0; k < 4; ++k)
                s += a[row * 4 + k] * b[k * 4 + col];
            out[row * 4 + col] = s;
        }
}

// Row vector perspective looking down +z, with clip depth from 0 at near to w at far.
static void perspective(float focal, float near_plane, float far_plane, float *out) {
    std::memset(out, 0, 16 * sizeof(float));
    out[0] = out[5] = focal;
    out[10] = far_plane / (far_plane - near_plane);
    out[11] = 1;
    out[14] = -near_plane * far_plane / (far_plane - near_plane);
}

static const float kIdentity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

static MeshDraw make_draw(MeshHandle mesh, MaterialHandle material, Cull cull = Cull::Back,
                          float far_plane = 100, const float *view = kIdentity) {
    float proj[16];
    perspective(1, 1, far_plane, proj);
    MeshDraw d;
    d.mesh = mesh;
    d.material = material;
    d.cull = cull;
    multiply(view, proj, d.view_projection);
    return d;
}

static MaterialHandle material_of(Blend blend = Blend::Opaque, bool depth_test = false,
                                  bool depth_write = false, TextureHandle texture = kNoTexture,
                                  Wrap wrap = Wrap::Clamp) {
    MaterialDef def;
    def.texture = texture;
    def.blend = blend;
    def.depth_test = depth_test;
    def.depth_write = depth_write;
    def.wrap = wrap;
    return register_material(def);
}

// An indexed quad facing the camera at depth z. Its half size in world units equals z, so it fills
// the frame exactly when half == z. u runs u0 to u1 across and v 0 to 1 down.
static MeshHandle quad_mesh(float z, float half, float r, float g, float b, float a, float u0 = 0,
                            float u1 = 1) {
    const Vertex v[4] = {{-half, -half, z, u0, 1, r, g, b, a},
                         {half, -half, z, u1, 1, r, g, b, a},
                         {half, half, z, u1, 0, r, g, b, a},
                         {-half, half, z, u0, 0, r, g, b, a}};
    const uint32_t i[6] = {0, 1, 2, 0, 2, 3};
    return register_mesh(v, i);
}

static void dedup() {
    registry_clear();
    std::vector<Vertex> tri = {
        {0, 0, 5, 0, 0, 1, 0, 0, 1}, {1, 0, 5, 1, 0, 0, 1, 0, 1}, {0, 1, 5, 0, 1, 0, 0, 1, 1}};
    const MeshHandle a = register_mesh(tri);
    CHECK(a != kNoMesh && mesh_count() == 1);
    const std::vector<Vertex> copy = tri; // other memory, same bytes
    CHECK(register_mesh(copy) == a && mesh_count() == 1);
    const Mesh *m = mesh(a);
    CHECK(m && m->vertices.size() == 3 && !std::memcmp(m->vertices.data(), copy.data(), 3 * 36));
    // One bit of one float is a different mesh.
    tri[2].v = std::nextafter(tri[2].v, 2.f);
    const MeshHandle b = register_mesh(tri);
    CHECK(b != kNoMesh && b != a && mesh_count() == 2);
    // The same vertices indexed in another order are another mesh, and an index list dedups too.
    const Vertex quad[4] = {{0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}};
    const uint32_t first[6] = {0, 1, 2, 0, 2, 3}, second[6] = {0, 2, 1, 0, 3, 2};
    const MeshHandle c = register_mesh(quad, first), d = register_mesh(quad, second);
    CHECK(c != d && register_mesh(quad, first) == c && register_mesh(quad, second) == d);
    CHECK(mesh_count() == 4);
    // Refused input registers nothing.
    const uint32_t bad[3] = {0, 1, 4}, two[2] = {0, 1};
    CHECK(register_mesh({}) == kNoMesh);
    CHECK(register_mesh({quad, 2}) == kNoMesh);
    CHECK(register_mesh(quad, bad) == kNoMesh);
    CHECK(register_mesh(quad, {first, 4}) == kNoMesh);
    CHECK(register_mesh(quad, two) == kNoMesh);
    CHECK(mesh_count() == 4 && mesh(kNoMesh) == nullptr && mesh(77) == nullptr);
    // Submitting needs a registered mesh and material.
    const MaterialHandle mat = material_of();
    const uint64_t next = next_draw_id();
    CHECK(submit_mesh(make_draw(kNoMesh, mat)) == 0);
    CHECK(submit_mesh(make_draw(a, kNoMaterial)) == 0);
    CHECK(submit_mesh(make_draw(99, mat)) == 0 && next_draw_id() == next);
    const uint64_t id = submit_mesh(make_draw(a, mat));
    CHECK(id == next && draw(id) && draw(id)->kind == DrawKind::Mesh && draw(id)->mesh.mesh == a);
    registry_clear();
    CHECK(mesh_count() == 0 && mesh(a) == nullptr && draw(id) == nullptr);
}

static void unlimited_growth() {
    registry_clear();
    const MaterialHandle mat = material_of();
    constexpr int kMeshes = 20000;
    const Mesh *first = nullptr;
    std::vector<uint64_t> ids;
    uint64_t previous = next_draw_id() - 1;
    bool monotonic = true, handles = true;
    for (int i = 0; i < kMeshes; ++i) {
        const Vertex v[3] = {{float(i), 0, 5}, {float(i) + 1, 0, 5}, {float(i), 1, 5}};
        const MeshHandle h = register_mesh(v);
        handles = handles && h == MeshHandle(i);
        if (i == 0)
            first = mesh(h);
        const uint64_t id = submit_mesh(make_draw(h, mat));
        if (i % 3 == 2) { // quads and meshes share one id counter
            const Quad q{0, 0, 4, 4};
            const uint64_t qid = submit_quads({&q, 1}, mat, 128, 128);
            monotonic = monotonic && qid == id + 1;
            previous = qid;
            continue;
        }
        monotonic = monotonic && id != 0 && id == previous + 1;
        previous = id;
        ids.push_back(id);
    }
    CHECK(handles && monotonic);
    CHECK(mesh_count() == kMeshes && draw_count() == kMeshes + kMeshes / 3);
    CHECK(mesh(0) == first && first->vertices.size() == 3 && first->vertices[1].x == 1.f);
    // One large mesh registers whole.
    std::vector<Vertex> big(300000);
    for (size_t i = 0; i < big.size(); ++i)
        big[i].x = float(i);
    const MeshHandle h = register_mesh(big);
    CHECK(h == MeshHandle(kMeshes) && mesh(h)->vertices.size() == big.size());
    CHECK(register_mesh(big) == h);
    // Release works on mesh draws as it does on quads.
    const uint64_t mark = ids[ids.size() / 2];
    release_draws_before(mark);
    CHECK(draw(ids.front()) == nullptr && draw(mark) != nullptr &&
          draw(mark)->mesh.mesh != kNoMesh);
    CHECK(draw(ids.back()) != nullptr);
    release_draws_before(next_draw_id());
    CHECK(draw_count() == 0 && mesh_count() == kMeshes + 1);
}

static void clipping() {
    registry_clear();
    const MaterialHandle mat = material_of();
    // A floor from 5 behind the camera to 20 ahead, one unit below the eye.
    const Vertex ground[4] = {{-20, -1, -5, 0, 0, 1, 1, 1, 1},
                              {20, -1, -5, 0, 0, 1, 1, 1, 1},
                              {20, -1, 20, 0, 0, 1, 1, 1, 1},
                              {-20, -1, 20, 0, 0, 1, 1, 1, 1}};
    const uint32_t idx[6] = {0, 1, 2, 0, 2, 3};
    const MeshHandle h = register_mesh(ground, idx);
    // The far plane at 15 puts the far edge on row 68. The near plane at 1 puts the floor edge on
    // the bottom row: without clipping the part behind the eye would smear across the frame.
    const uint64_t id = submit_mesh(make_draw(h, mat, Cull::None, 15));
    target();
    play({{true, 0, id}});
    CHECK(pixel(0, 127) == 0xFFFFFF && pixel(127, 127) == 0xFFFFFF && pixel(64, 100) == 0xFFFFFF);
    CHECK(pixel(0, 70) == 0xFFFFFF && pixel(127, 70) == 0xFFFFFF);
    CHECK(pixel(64, 66) == 0 && pixel(64, 40) == 0 && pixel(64, 0) == 0);
    // A triangle wholly behind the eye draws nothing and is not a miss.
    const Vertex behind[3] = {{-5, -5, -5}, {5, -5, -5}, {0, 5, -3}};
    const uint64_t behind_id = submit_mesh(make_draw(register_mesh(behind), mat, Cull::None));
    target();
    const uint32_t blank = frame_hash();
    const uint64_t pixels = gs_native_pixels, missed = gs_native_missed;
    play({{true, 0, behind_id}});
    CHECK(gs_native_pixels == pixels && gs_native_missed == missed && frame_hash() == blank);
    // A triangle with its apex behind the eye still draws the part in front. The base sits at depth
    // 10 on row 96 and the wedge above it runs to the top of the frame along the middle.
    const Vertex wedge[3] = {{-5, -5, 10}, {5, -5, 10}, {0, 5, -1}};
    const uint64_t wedge_id = submit_mesh(make_draw(register_mesh(wedge), mat, Cull::None));
    target();
    play({{true, 0, wedge_id}});
    CHECK(gs_native_pixels > pixels);
    CHECK(pixel(64, 80) == 0xFFFFFF && pixel(64, 2) == 0xFFFFFF && pixel(40, 80) == 0xFFFFFF);
    CHECK(pixel(2, 80) == 0 && pixel(64, 110) == 0);
    // A non finite matrix draws nothing.
    MeshDraw broken = make_draw(h, mat, Cull::None);
    broken.model[0] = std::nanf("");
    const uint64_t broken_id = submit_mesh(broken);
    target();
    play({{true, 0, broken_id}});
    CHECK(pixel(64, 100) == 0);
}

static void culling() {
    registry_clear();
    const MaterialHandle mat = material_of();
    // Counter clockwise with y up is the front face.
    const Vertex front[3] = {{-5, -5, 10, 0, 0, 1, 1, 1, 1},
                             {5, -5, 10, 0, 0, 1, 1, 1, 1},
                             {0, 5, 10, 0, 0, 1, 1, 1, 1}};
    const Vertex back[3] = {front[0], front[2], front[1]};
    const MeshHandle f = register_mesh(front), b = register_mesh(back);
    auto drawn = [&](MeshHandle m, Cull cull) {
        const uint64_t id = submit_mesh(make_draw(m, mat, cull));
        target();
        play({{true, 0, id}});
        return pixel(64, 70) == 0xFFFFFF;
    };
    CHECK(drawn(f, Cull::Back) && !drawn(b, Cull::Back));
    CHECK(!drawn(f, Cull::Front) && drawn(b, Cull::Front));
    CHECK(drawn(f, Cull::None) && drawn(b, Cull::None));
    // A mirrored model matrix turns the front into a back.
    MeshDraw mirrored = make_draw(f, mat, Cull::Back);
    mirrored.model[0] = -1;
    const uint64_t id = submit_mesh(mirrored);
    target();
    play({{true, 0, id}});
    CHECK(pixel(64, 70) == 0);
}

static void depth_against_guest() {
    registry_clear();
    const MaterialHandle solid = material_of(Blend::Opaque, true, true);
    const MaterialHandle always = material_of();
    // At depth 10 with the planes at 1 and 100 the Z is about 0x1745D174. Guest Z of 0x10000000 is
    // farther than that and 0x30000000 is nearer.
    const MeshHandle blue = quad_mesh(10, 10, 0, 0, 1, 1);
    const uint64_t mesh_id = submit_mesh(make_draw(blue, solid, Cull::Back));
    const uint64_t over_id = submit_mesh(make_draw(blue, always, Cull::Back));
    std::vector<Step> steps;
    guest_ztest(steps, 1);
    guest_sprite(steps, 0, 0, 32, 32, 0x0000FF, 0x10000000);  // far behind the mesh
    guest_sprite(steps, 64, 0, 32, 32, 0x00FF00, 0x30000000); // in front of the mesh
    steps.push_back({true, 0, mesh_id});
    guest_ztest(steps, 2);
    guest_sprite(steps, 96, 96, 24, 24, 0xFFFFFF, 0x10000000); // behind what the mesh wrote
    guest_sprite(steps, 8, 96, 24, 24, 0x00FFFF, 0x50000000);  // in front of it
    target();
    play(steps);
    CHECK(pixel(10, 10) == 0xFF0000);   // the mesh is nearer than the guest sprite
    CHECK(pixel(80, 10) == 0x00FF00);   // the guest sprite is nearer than the mesh
    CHECK(pixel(50, 50) == 0xFF0000);   // plain mesh
    CHECK(pixel(110, 110) == 0xFF0000); // the mesh wrote depth, so the guest loses
    CHECK(pixel(20, 110) == 0x00FFFF);  // and wins when it is nearer
    const uint32_t z = gs_px_read(PSMZ32, 0x40 * 32, 2, 50, 50);
    CHECK(z > 0x1745D174u - 0x10000 && z < 0x1745D174u + 0x10000);
    // Without the depth test the mesh covers the nearer guest sprite as well.
    steps.clear();
    guest_ztest(steps, 1);
    guest_sprite(steps, 64, 0, 32, 32, 0x00FF00, 0x30000000);
    steps.push_back({true, 0, over_id});
    target();
    play(steps);
    CHECK(pixel(80, 10) == 0xFF0000);
    CHECK(gs_px_read(PSMZ32, 0x40 * 32, 2, 50, 50) == 0); // and wrote no depth

    // Meshes order against each other by depth, not by submission: near first, then far.
    const MeshHandle near_red = quad_mesh(5, 2, 1, 0, 0, 1),
                     far_green = quad_mesh(20, 20, 0, 1, 0, 1);
    const uint64_t near_id = submit_mesh(make_draw(near_red, solid));
    const uint64_t far_id = submit_mesh(make_draw(far_green, solid));
    target();
    play({{true, 0, near_id}, {true, 0, far_id}});
    CHECK(pixel(64, 64) == 0x0000FF && pixel(10, 10) == 0x00FF00);
    target();
    play({{true, 0, far_id}, {true, 0, near_id}});
    CHECK(pixel(64, 64) == 0x0000FF && pixel(10, 10) == 0x00FF00);
    // The frame mask and a masked depth buffer both hold.
    target();
    reg(R_ZBUF_1, 0x40 | 1ull << 32);
    play({{true, 0, near_id}});
    CHECK(pixel(64, 64) == 0x0000FF && gs_px_read(PSMZ32, 0x40 * 32, 2, 64, 64) == 0);
}

static void order_with_guest() {
    registry_clear();
    const MaterialHandle flat = material_of();
    const MeshHandle tri = quad_mesh(10, 5, 0, 0, 1, 1); // blue, pixels 32 to 96
    const uint64_t blue = submit_mesh(make_draw(tri, flat));
    const Quad q{16, 16, 64, 64, 0, 0, 0, 0, {0, 1, 0, 1}};
    const uint64_t green = submit_quads({&q, 1}, flat, 128, 128);
    std::vector<Step> steps;
    guest_sprite(steps, 0, 0, 128, 128, 0x0000FF);
    steps.push_back({true, 0, blue});
    guest_sprite(steps, 60, 60, 8, 8, 0xFFFFFF);
    steps.push_back({true, 0, green});
    steps.push_back({true, 0, blue});
    target();
    play(steps);
    CHECK(pixel(2, 2) == 0x0000FF);   // guest red
    CHECK(pixel(30, 30) == 0x00FF00); // the quad, later than the first mesh
    CHECK(pixel(64, 64) == 0xFF0000); // the second mesh, after the guest sprite
    CHECK(pixel(100, 100) == 0x0000FF);
    const uint32_t first = frame_hash();
    // A replay draws the same pixels, and released ids draw nothing.
    target();
    play(steps);
    CHECK(frame_hash() == first);
    release_draws_before(next_draw_id());
    target();
    const uint64_t missed = gs_native_missed;
    play(steps);
    CHECK(gs_native_missed == missed + 3 && pixel(30, 30) == 0x0000FF && pixel(64, 64) == 0xFFFFFF);
    // A mesh the registry lost is a miss too.
    const uint64_t id = submit_mesh(make_draw(tri, flat));
    registry_clear();
    target();
    play({{true, 0, id}});
    CHECK(gs_native_missed == missed + 4);
}

static void textures_and_scissor() {
    registry_clear();
    const std::vector<uint32_t> texels = {0xFF0000FFu, 0xFF00FF00u, 0xFFFF0000u, 0xFFFFFFFFu};
    const TextureHandle tex = register_texture(2, 2, texels);
    const MeshHandle full = quad_mesh(10, 10, 1, 1, 1, 1);
    const uint64_t id = submit_mesh(make_draw(full, material_of(Blend::Opaque, false, false, tex)));
    target();
    play({{true, 0, id}});
    CHECK(pixel(10, 10) == 0x0000FF && pixel(100, 10) == 0x00FF00);
    CHECK(pixel(10, 100) == 0xFF0000 && pixel(100, 100) == 0xFFFFFF);
    // The vertex color tints the texel.
    const MeshHandle tinted = quad_mesh(10, 10, 0.5f, 1, 1, 1);
    const uint64_t tint =
        submit_mesh(make_draw(tinted, material_of(Blend::Opaque, false, false, tex)));
    target();
    play({{true, 0, tint}});
    CHECK(near_channel(pixel(10, 10), 0, 128, 1) && pixel(100, 10) == 0x00FF00);
    // The frame is the scissor box, and nothing draws outside it.
    target();
    reg(R_SCISSOR_1, 63ull << 16 | 63ull << 48);
    play({{true, 0, id}});
    CHECK(pixel(10, 10) == 0x0000FF && pixel(60, 10) == 0x00FF00);
    CHECK(pixel(10, 60) == 0xFF0000 && pixel(60, 60) == 0xFFFFFF);
    CHECK(pixel(80, 80) == 0 && pixel(80, 10) == 0 && pixel(10, 80) == 0);
    // A box that does not start at the origin.
    target();
    reg(R_SCISSOR_1, 95ull << 16 | 32ull << 0 | 95ull << 48 | 32ull << 32);
    play({{true, 0, id}});
    CHECK(pixel(40, 40) == 0x0000FF && pixel(90, 90) == 0xFFFFFF && pixel(20, 20) == 0);
    CHECK(pixel(100, 100) == 0);

    // Wrap: two texels across a quad whose u runs 0 to 2.
    const TextureHandle strip =
        register_texture(2, 1, std::vector<uint32_t>{0xFF0000FFu, 0xFF00FF00u});
    const MeshHandle wide = quad_mesh(10, 10, 1, 1, 1, 1, 0, 2);
    const uint64_t repeat =
        submit_mesh(make_draw(wide, material_of(Blend::Opaque, false, false, strip, Wrap::Repeat)));
    const uint64_t clamp =
        submit_mesh(make_draw(wide, material_of(Blend::Opaque, false, false, strip, Wrap::Clamp)));
    target();
    play({{true, 0, repeat}});
    CHECK(pixel(16, 64) == 0x0000FF && pixel(48, 64) == 0x00FF00);
    CHECK(pixel(80, 64) == 0x0000FF && pixel(112, 64) == 0x00FF00);
    target();
    play({{true, 0, clamp}});
    CHECK(pixel(16, 64) == 0x0000FF && pixel(80, 64) == 0x00FF00 && pixel(112, 64) == 0x00FF00);
}

static void perspective_interpolation() {
    registry_clear();
    // A floor strip with u 0 at depth 2 and 1 at depth 10 over a red and green texture. The seam at
    // u one half is at depth 6, row 74.7. Interpolating u linearly on screen would put it at
    // row 83.
    const TextureHandle strip =
        register_texture(2, 1, std::vector<uint32_t>{0xFF0000FFu, 0xFF00FF00u});
    const Vertex v[4] = {{-20, -1, 2, 0, 0, 1, 1, 1, 1},
                         {20, -1, 2, 0, 0, 1, 1, 1, 1},
                         {20, -1, 10, 1, 0, 1, 1, 1, 1},
                         {-20, -1, 10, 1, 0, 1, 1, 1, 1}};
    const uint32_t idx[6] = {0, 1, 2, 0, 2, 3};
    const uint64_t id = submit_mesh(make_draw(
        register_mesh(v, idx), material_of(Blend::Opaque, false, false, strip), Cull::None));
    target();
    play({{true, 0, id}});
    CHECK(pixel(64, 90) == 0x0000FF && pixel(64, 82) == 0x0000FF && pixel(64, 78) == 0x0000FF);
    CHECK(pixel(64, 72) == 0x00FF00 && pixel(64, 71) == 0x00FF00);
    CHECK(pixel(64, 69) == 0 && pixel(64, 97) == 0); // the strip ends at depth 10 and depth 2

    // Vertex color interpolates across the face: red grows left to right.
    const Vertex g[4] = {{-10, -10, 10, 0, 1, 0, 0, 0, 1},
                         {10, -10, 10, 0, 1, 1, 0, 0, 1},
                         {10, 10, 10, 0, 0, 1, 0, 0, 1},
                         {-10, 10, 10, 0, 0, 0, 0, 0, 1}};
    const uint64_t grad = submit_mesh(make_draw(register_mesh(g, idx), material_of()));
    target();
    play({{true, 0, grad}});
    CHECK(near_channel(pixel(1, 64), 0, 2, 2) && near_channel(pixel(126, 64), 0, 253, 2));
    CHECK(near_channel(pixel(63, 64), 0, 127, 3) && near_channel(pixel(95, 64), 0, 191, 3));
    CHECK(near_channel(pixel(63, 10), 0, 127, 3) && near_channel(pixel(63, 64), 8, 0, 0));
}

static void blend_modes() {
    registry_clear();
    const MeshHandle white_half = quad_mesh(10, 10, 1, 1, 1, 0.5f);
    const MeshHandle red_half = quad_mesh(10, 10, 1, 0, 0, 0.5f);
    const MeshHandle clear = quad_mesh(10, 10, 1, 1, 1, 0);
    const uint64_t opaque = submit_mesh(make_draw(red_half, material_of(Blend::Opaque)));
    const uint64_t alpha = submit_mesh(make_draw(white_half, material_of(Blend::Alpha)));
    const uint64_t add = submit_mesh(make_draw(red_half, material_of(Blend::Add)));
    const uint64_t none = submit_mesh(make_draw(clear, material_of(Blend::Alpha)));
    std::vector<Step> base;
    guest_sprite(base, 0, 0, 128, 128, 0x404040);
    auto run = [&](uint64_t id) {
        std::vector<Step> steps = base;
        steps.push_back({true, 0, id});
        target();
        play(steps);
        return pixel(64, 64);
    };
    CHECK(run(opaque) == 0x0000FF); // opaque ignores alpha
    const uint32_t a = run(alpha);  // half white over grey 64 is 160
    CHECK(near_channel(a, 0, 160, 1) && near_channel(a, 8, 160, 1) && near_channel(a, 16, 160, 1));
    const uint32_t d = run(add); // half red adds 128 to the red channel of 64
    CHECK(near_channel(d, 0, 192, 1) && near_channel(d, 8, 64, 0) && near_channel(d, 16, 64, 0));
    CHECK(run(none) == 0x404040); // zero alpha leaves the frame
}

static void interpolated_pose() {
    registry_clear();
    const MeshHandle wall = quad_mesh(10, 5, 0, 0, 1, 1); // 32 to 96 at the origin pose
    const MaterialHandle mat = material_of();
    dfs::sys::Pose previous, current;
    current.pos[0] = 2;
    // The camera moves 2 units along x between ticks: the wall moves 6.4 pixels per unit to the
    // left.
    const int probes[4] = {22, 28, 86, 92};
    const bool expect[3][4] = {
        {false, false, true, true}, {false, true, true, false}, {true, true, false, false}};
    const float alphas[3] = {0.f, 0.5f, 1.f};
    uint32_t hashes[3];
    for (int i = 0; i < 3; ++i) {
        float view[16];
        dfs::sys::view_from_pose(dfs::sys::interpolate(previous, current, alphas[i]), view);
        const uint64_t id = submit_mesh(make_draw(wall, mat, Cull::Back, 100, view));
        target();
        play({{true, 0, id}});
        hashes[i] = frame_hash();
        for (int p = 0; p < 4; ++p)
            CHECK((pixel(probes[p], 64) != 0) == expect[i][p]);
    }
    CHECK(hashes[0] != hashes[1] && hashes[1] != hashes[2]);

    // The live camera feeds the same pose from two ticks and blends at the tick alpha.
    auto &camera = dfs::sys::live_camera();
    camera.reset();
    float view[16], half[16];
    dfs::sys::view_from_pose(previous, view);
    camera.capture(view);
    camera.tick();
    dfs::sys::view_from_pose(current, view);
    camera.capture(view);
    camera.tick();
    CHECK(camera.view_at(0.5f, half) && std::fabs(half[12] + 1.f) < 1e-5f);
    const uint64_t live = submit_mesh(make_draw(wall, mat, Cull::Back, 100, half));
    target();
    play({{true, 0, live}});
    CHECK(frame_hash() == hashes[1]);

    // A teleport draws the current pose with no streak, whatever the alpha.
    dfs::sys::Pose far_away = current;
    far_away.pos[0] = 5000;
    uint32_t cut[2];
    const float teleports[2] = {0.5f, 1.f};
    for (int i = 0; i < 2; ++i) {
        float v[16];
        const dfs::sys::Pose pose = dfs::sys::interpolate(current, far_away, teleports[i]);
        CHECK(pose.pos[0] == 5000);
        dfs::sys::view_from_pose(pose, v);
        const uint64_t id = submit_mesh(make_draw(wall, mat, Cull::Back, 100, v));
        target();
        play({{true, 0, id}});
        cut[i] = frame_hash();
    }
    CHECK(cut[0] == cut[1]);
    camera.reset();
}

int main() {
    gs_init();
    dedup();
    unlimited_growth();
    clipping();
    culling();
    depth_against_guest();
    order_with_guest();
    textures_and_scissor();
    perspective_interpolation();
    blend_modes();
    interpolated_pose();
    if (failures)
        return 1;
    std::printf("world mesh ok\n");
    return 0;
}
