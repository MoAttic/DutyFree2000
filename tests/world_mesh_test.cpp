// SPDX-License-Identifier: GPL-3.0-or-later
// Native 3D meshes through the GPU bridge, against a recording device: content deduplication,
// growth with no fixed count, perspective clipping, culling, the depth state and ordering against
// guest draws, texture and blend state, and interpolated poses from sys_interp.h. The recorded
// triangles are probed for the pixel centers they cover. No pixel is stored.
#include "dfs_check.h"
#include "fakes/gpu_probe.h"
#include "renderer/r_gs_gpu.h"
#include "renderer/r_native.h"
#include "renderer/r_public.h"
#include "sys/sys_interp.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

using namespace dfs;
using namespace dfs::renderer;
using test::RecordedDraw;

namespace {
test::FakeGpu g_gpu;
/** The frame is 128 by 128 pixels and the scene probes are in those pixels. */
constexpr int kSide = 128;

/** Replays every list at once, as the device thread does. */
void serve() {
    (void)sys::gpu_service(g_gpu.api());
}

/** One step of a scene: a native draw by id or a guest sprite. */
struct Step {
    uint64_t native_id = 0;
    GsDraw guest{};
    bool is_native = false;
};

/** A native draw step. */
Step native_step(uint64_t id) {
    Step step;
    step.native_id = id;
    step.is_native = true;
    return step;
}

/** FRAME with fbw 2 and the scissor box the scene asks for. */
GsTarget frame_target(int x0 = 0, int y0 = 0, int x1 = kSide - 1, int y1 = kSide - 1) {
    GsTarget t{};
    t.zpsm = 0x30;
    t.fbw = 2;
    t.zbp = 0x1000;
    t.sx0 = x0;
    t.sy0 = y0;
    t.sx1 = x1;
    t.sy1 = y1;
    return t;
}

/** A guest sprite that is not a clear, because the alpha test is on. */
Step guest_sprite(const GsTarget &t, float x0, float y0, float x1, float y1) {
    Step step;
    step.guest.kind = GsPrimitive::Sprite;
    step.guest.vertex_count = 2;
    step.guest.vertices[0] = {x0, y0, 0, 128, 128, 128, 128, 0, 0, 1, 0, false};
    step.guest.vertices[1] = {x1, y1, 0, 128, 128, 128, 128, 0, 0, 1, 0, false};
    step.guest.target = t;
    step.guest.state.ate = true;
    step.guest.state.atst = 1;
    step.guest.state.colclamp = true;
    return step;
}

/** Plays the steps into a fresh bridge and returns what the device replayed, draw by draw. */
std::vector<RecordedDraw> play(const std::vector<Step> &steps, const GsTarget &t = frame_target()) {
    gs_gpu_reset();
    // The display makes the target the whole frame high, whatever the scissor of the scene.
    sys::GpuDisplay shown;
    const GsDisplay display{t.fbp, t.fbw, 0, 0, 0, kSide, kSide, false, 0};
    CHECK(gs_gpu_present(display, shown));
    g_gpu.clear();
    for (const Step &step : steps) {
        if (step.is_native) {
            gs_gpu_native_draw(step.native_id, t, GsPixelState{});
        } else {
            gs_gpu_draw(step.guest);
        }
    }
    CHECK(gs_gpu_present(display, shown));
    return g_gpu.draws();
}

/** Plays one native draw. */
std::vector<RecordedDraw> play(uint64_t id, const GsTarget &t = frame_target()) {
    return play(std::vector<Step>{native_step(id)}, t);
}

/** Says whether any draw covers the pixel of the 128 by 128 frame. */
bool lit(const std::vector<RecordedDraw> &draws, int x, int y) {
    return test::any_covers(draws, kSide, kSide, x, y);
}

/** The depth the device stores for a vertex of a clip space draw, nearer is larger. */
double stored_depth(const MoTechGpuVertex &v) {
    return 1.0 - double(v.z) / double(v.w);
}

void multiply(const float *a, const float *b, float *out) {
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col) {
            float s = 0;
            for (int k = 0; k < 4; ++k)
                s += a[row * 4 + k] * b[k * 4 + col];
            out[row * 4 + col] = s;
        }
}

// Row vector perspective looking down +z, with clip depth from 0 at near to w at far.
void perspective(float focal, float near_plane, float far_plane, float *out) {
    std::memset(out, 0, 16 * sizeof(float));
    out[0] = out[5] = focal;
    out[10] = far_plane / (far_plane - near_plane);
    out[11] = 1;
    out[14] = -near_plane * far_plane / (far_plane - near_plane);
}

const float kIdentity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

MeshDraw make_draw(MeshHandle mesh, MaterialHandle material, Cull cull = Cull::Back,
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

MaterialHandle material_of(Blend blend = Blend::Opaque, bool depth_test = false,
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
MeshHandle quad_mesh(float z, float half, float r, float g, float b, float a, float u0 = 0,
                     float u1 = 1) {
    const Vertex v[4] = {{-half, -half, z, u0, 1, r, g, b, a},
                         {half, -half, z, u1, 1, r, g, b, a},
                         {half, half, z, u1, 0, r, g, b, a},
                         {-half, half, z, u0, 0, r, g, b, a}};
    const uint32_t i[6] = {0, 1, 2, 0, 2, 3};
    return register_mesh(v, i);
}

void dedup() {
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
    CHECK(id == next && draw(id) && draw(id)->kind == DrawKind::Mesh &&
          draw(id)->meshes.front().mesh == a);
    registry_clear();
    CHECK(mesh_count() == 0 && mesh(a) == nullptr && draw(id) == nullptr);
}

void unlimited_growth() {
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
    // Each kind is released on its own, so mesh draws stay when the quads go, and the other way.
    const uint64_t mark = ids[ids.size() / 2];
    release_draws_before(mark, DrawKind::Quads);
    CHECK(draw(ids.front()) != nullptr && draw_count() > kMeshes);
    release_draws_before(mark, DrawKind::Mesh);
    CHECK(draw(ids.front()) == nullptr && draw(mark) != nullptr &&
          draw(mark)->meshes.front().mesh != kNoMesh);
    CHECK(draw(ids.back()) != nullptr);
    release_draws_before(next_draw_id(), DrawKind::Mesh);
    release_draws_before(next_draw_id(), DrawKind::Quads);
    CHECK(draw_count() == 0 && mesh_count() == kMeshes + 1);
}

void clipping() {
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
    auto drawn = play(submit_mesh(make_draw(h, mat, Cull::None, 15)));
    CHECK(lit(drawn, 0, 127) && lit(drawn, 127, 127) && lit(drawn, 64, 100));
    CHECK(lit(drawn, 0, 70) && lit(drawn, 127, 70));
    CHECK(!lit(drawn, 64, 66) && !lit(drawn, 64, 40) && !lit(drawn, 64, 0));
    // No vertex that reaches the device sits behind the near plane or has no positive w.
    for (const auto &d : drawn) {
        for (const auto &v : d.vertices)
            CHECK(v.w > 0 && v.z >= 0);
    }
    // A triangle wholly behind the eye records nothing and is no miss.
    const Vertex behind[3] = {{-5, -5, -5}, {5, -5, -5}, {0, 5, -3}};
    const uint64_t behind_id = submit_mesh(make_draw(register_mesh(behind), mat, Cull::None));
    CHECK(play(behind_id).empty());
    CHECK(gs_gpu_counters().native_draws == 1);
    // A triangle with its apex behind the eye still draws the part in front. The base sits at depth
    // 10 on row 96 and the wedge above it runs to the top of the frame along the middle.
    const Vertex wedge[3] = {{-5, -5, 10}, {5, -5, 10}, {0, 5, -1}};
    drawn = play(submit_mesh(make_draw(register_mesh(wedge), mat, Cull::None)));
    CHECK(lit(drawn, 64, 80) && lit(drawn, 64, 2) && lit(drawn, 40, 80));
    CHECK(!lit(drawn, 2, 80) && !lit(drawn, 64, 110));
    // A non finite matrix draws nothing.
    MeshDraw broken = make_draw(h, mat, Cull::None);
    broken.model[0] = std::nanf("");
    CHECK(play(submit_mesh(broken)).empty());
}

void culling() {
    registry_clear();
    const MaterialHandle mat = material_of();
    // Counter clockwise with y up is the front face.
    const Vertex front[3] = {{-5, -5, 10, 0, 0, 1, 1, 1, 1},
                             {5, -5, 10, 0, 0, 1, 1, 1, 1},
                             {0, 5, 10, 0, 0, 1, 1, 1, 1}};
    const Vertex back[3] = {front[0], front[2], front[1]};
    const MeshHandle f = register_mesh(front), b = register_mesh(back);
    auto drawn = [&](MeshHandle m, Cull cull) {
        return lit(play(submit_mesh(make_draw(m, mat, cull))), 64, 70);
    };
    CHECK(drawn(f, Cull::Back) && !drawn(b, Cull::Back));
    CHECK(!drawn(f, Cull::Front) && drawn(b, Cull::Front));
    CHECK(drawn(f, Cull::None) && drawn(b, Cull::None));
    // A mirrored model matrix turns the front into a back.
    MeshDraw mirrored = make_draw(f, mat, Cull::Back);
    mirrored.model[0] = -1;
    CHECK(!lit(play(submit_mesh(mirrored)), 64, 70));
}

void depth_against_guest() {
    registry_clear();
    const MaterialHandle solid = material_of(Blend::Opaque, true, true);
    const MaterialHandle always = material_of();
    // The depth state of the material reaches the pipeline: tested and written, or neither.
    const MeshHandle blue = quad_mesh(10, 10, 0, 0, 1, 1);
    auto drawn = play(submit_mesh(make_draw(blue, solid, Cull::Back)));
    CHECK(drawn.size() == 1 && drawn[0].pipeline.space == MOTECH_GPU_SPACE_CLIP);
    CHECK(drawn[0].pipeline.depth_test && drawn[0].pipeline.depth_write);
    CHECK(drawn[0].pipeline.depth_compare == MOTECH_GPU_COMPARE_GREATER_EQUAL);
    // At depth 10 with the planes at 1 and 100 the stored depth is about 0x1745D174 of the range.
    for (const auto &v : drawn[0].vertices)
        CHECK(std::fabs(stored_depth(v) - double(0x1745D174u) / 4294967295.0) < 1e-4);
    drawn = play(submit_mesh(make_draw(blue, always, Cull::Back)));
    CHECK(!drawn[0].pipeline.depth_test && !drawn[0].pipeline.depth_write);
    // A masked depth buffer holds: the material asks to write and the context says no.
    GsTarget masked = frame_target();
    masked.zmsk = true;
    drawn = play(submit_mesh(make_draw(blue, solid, Cull::Back)), masked);
    CHECK(drawn[0].pipeline.depth_test && !drawn[0].pipeline.depth_write);
    // Meshes order against each other by depth, not by submission: the nearer stores a larger
    // value.
    const MeshHandle near_red = quad_mesh(5, 2, 1, 0, 0, 1),
                     far_green = quad_mesh(20, 20, 0, 1, 0, 1);
    const uint64_t near_id = submit_mesh(make_draw(near_red, solid));
    const uint64_t far_id = submit_mesh(make_draw(far_green, solid));
    for (bool near_first : {true, false}) {
        drawn = play(std::vector<Step>{native_step(near_first ? near_id : far_id),
                                       native_step(near_first ? far_id : near_id)});
        CHECK(drawn.size() == 2);
        const auto &near_draw = drawn[near_first ? 0 : 1], &far_draw = drawn[near_first ? 1 : 0];
        CHECK(stored_depth(near_draw.vertices[0]) > stored_depth(far_draw.vertices[0]));
        CHECK(lit({near_draw}, 64, 64) && !lit({near_draw}, 10, 10) && lit({far_draw}, 10, 10));
    }
}

void order_with_guest() {
    registry_clear();
    const MaterialHandle flat = material_of();
    const MeshHandle tri = quad_mesh(10, 5, 0, 0, 1, 1); // blue, pixels 32 to 96
    const uint64_t blue = submit_mesh(make_draw(tri, flat));
    const Quad q{16, 16, 64, 64, 0, 0, 0, 0, {0, 1, 0, 1}};
    const uint64_t green = submit_quads({&q, 1}, flat, 128, 128);
    const GsTarget t = frame_target();
    const std::vector<Step> steps = {guest_sprite(t, 0, 0, 128, 128), native_step(blue),
                                     guest_sprite(t, 60, 60, 68, 68), native_step(green),
                                     native_step(blue)};
    // Everything lands in one pass on one target in packet order, native draws between guest ones.
    auto drawn = play(steps);
    CHECK(drawn.size() == 5);
    const MoTechGpuSpace expect[5] = {MOTECH_GPU_SPACE_TARGET, MOTECH_GPU_SPACE_CLIP,
                                      MOTECH_GPU_SPACE_TARGET, MOTECH_GPU_SPACE_TARGET,
                                      MOTECH_GPU_SPACE_CLIP};
    for (size_t i = 0; i < drawn.size() && i < 5; ++i)
        CHECK(drawn[i].pipeline.space == expect[i] && drawn[i].target == drawn[0].target);
    CHECK(gs_gpu_counters().passes == 1 && gs_gpu_counters().native_draws == 3);
    CHECK(lit({drawn[1]}, 64, 64) && !lit({drawn[1]}, 10, 10));
    CHECK(lit({drawn[3]}, 30, 30) && !lit({drawn[3]}, 100, 100));
    const uint32_t first = test::hash_draws(drawn);
    // A replay records the same triangles, and released ids record nothing.
    CHECK(test::hash_draws(play(steps)) == first);
    release_draws_before(next_draw_id(), DrawKind::Mesh);
    release_draws_before(next_draw_id(), DrawKind::Quads);
    drawn = play(steps);
    CHECK(drawn.size() == 2 && gs_gpu_counters().native_draws == 0);
    // A mesh the registry lost records nothing either.
    const uint64_t id = submit_mesh(make_draw(tri, flat));
    registry_clear();
    CHECK(play(id).empty() && gs_gpu_counters().native_draws == 0);
}

void textures_and_scissor() {
    registry_clear();
    const std::vector<uint32_t> texels = {0xFF0000FFu, 0xFF00FF00u, 0xFFFF0000u, 0xFFFFFFFFu};
    const TextureHandle tex = register_texture(2, 2, texels);
    const MeshHandle full = quad_mesh(10, 10, 1, 1, 1, 1);
    const uint64_t id = submit_mesh(make_draw(full, material_of(Blend::Opaque, false, false, tex)));
    auto drawn = play(std::vector<Step>{native_step(id), native_step(id)});
    CHECK(drawn.size() == 2 && drawn[0].pipeline.textured);
    CHECK(drawn[0].pipeline.sampler.texture != MOTECH_GPU_NO_NAME);
    CHECK(drawn[0].pipeline.sampler.texture == drawn[1].pipeline.sampler.texture);
    CHECK(!drawn[0].pipeline.sampler.linear &&
          drawn[0].pipeline.sampler.wrap_u == MOTECH_GPU_WRAP_CLAMP);
    CHECK(drawn[0].pipeline.sampler.function == MOTECH_GPU_TEX_MODULATE);
    CHECK(gs_gpu_counters().texture_uploads == 1 && gs_gpu_counters().texture_bytes == 16);
    CHECK(lit(drawn, 10, 10) && lit(drawn, 100, 100));
    // The vertex color tints the texel and the alpha is brought to the unit of a texel byte.
    const MeshHandle tinted = quad_mesh(10, 10, 0.5f, 1, 1, 1);
    drawn = play(submit_mesh(make_draw(tinted, material_of(Blend::Opaque, false, false, tex))));
    CHECK(drawn[0].vertices[0].r == 0.5f && drawn[0].vertices[0].g == 1.0f);
    CHECK(std::fabs(drawn[0].vertices[0].a - 128.0f / 255.0f) < 1e-6f);
    // The frame is the scissor box, and nothing draws outside it.
    drawn = play(id, frame_target(0, 0, 63, 63));
    CHECK(drawn[0].pipeline.scissor.x == 0 && drawn[0].pipeline.scissor.width == 64 &&
          drawn[0].pipeline.scissor.height == 64);
    CHECK(lit(drawn, 10, 10) && lit(drawn, 60, 10) && lit(drawn, 10, 60) && lit(drawn, 60, 60));
    CHECK(!lit(drawn, 80, 80) && !lit(drawn, 80, 10) && !lit(drawn, 10, 80));
    // A box that does not start at the origin.
    drawn = play(id, frame_target(32, 32, 95, 95));
    CHECK(drawn[0].pipeline.scissor.x == 32 && drawn[0].pipeline.scissor.y == 32);
    CHECK(lit(drawn, 40, 40) && lit(drawn, 90, 90) && !lit(drawn, 20, 20) && !lit(drawn, 100, 100));

    // Wrap: two texels across a quad whose u runs 0 to 2.
    const TextureHandle strip =
        register_texture(2, 1, std::vector<uint32_t>{0xFF0000FFu, 0xFF00FF00u});
    const MeshHandle wide = quad_mesh(10, 10, 1, 1, 1, 1, 0, 2);
    const uint64_t repeat =
        submit_mesh(make_draw(wide, material_of(Blend::Opaque, false, false, strip, Wrap::Repeat)));
    const uint64_t clamp =
        submit_mesh(make_draw(wide, material_of(Blend::Opaque, false, false, strip, Wrap::Clamp)));
    drawn = play(repeat);
    CHECK(drawn[0].pipeline.sampler.wrap_u == MOTECH_GPU_WRAP_REPEAT &&
          drawn[0].pipeline.sampler.wrap_v == MOTECH_GPU_WRAP_REPEAT);
    CHECK(drawn[0].vertices[0].s == 0.0f && drawn[0].vertices[1].s == 2.0f);
    drawn = play(clamp);
    CHECK(drawn[0].pipeline.sampler.wrap_u == MOTECH_GPU_WRAP_CLAMP);
}

void perspective_interpolation() {
    registry_clear();
    // A floor strip with u 0 at depth 2 and 1 at depth 10. The device interpolates u over w, which
    // is the perspective correct value, so the vertices keep their depth in w and u as authored.
    const TextureHandle strip =
        register_texture(2, 1, std::vector<uint32_t>{0xFF0000FFu, 0xFF00FF00u});
    const Vertex v[4] = {{-20, -1, 2, 0, 0, 1, 1, 1, 1},
                         {20, -1, 2, 0, 0, 1, 1, 1, 1},
                         {20, -1, 10, 1, 0, 1, 1, 1, 1},
                         {-20, -1, 10, 1, 0, 1, 1, 1, 1}};
    const uint32_t idx[6] = {0, 1, 2, 0, 2, 3};
    auto drawn = play(submit_mesh(make_draw(
        register_mesh(v, idx), material_of(Blend::Opaque, false, false, strip), Cull::None)));
    CHECK(drawn.size() == 1 && drawn[0].vertices.size() == 6);
    float near_w = 1e9f, far_w = 0;
    for (const auto &vertex : drawn[0].vertices) {
        near_w = std::min(near_w, vertex.w);
        far_w = std::max(far_w, vertex.w);
        CHECK(vertex.s == (vertex.w == 2.0f ? 0.0f : 1.0f));
    }
    CHECK(near_w == 2.0f && far_w == 10.0f);
    CHECK(lit(drawn, 64, 90) && lit(drawn, 64, 78) && lit(drawn, 64, 72) && lit(drawn, 64, 71));
    CHECK(!lit(drawn, 64, 69) && !lit(drawn, 64, 97)); // the strip ends at depth 10 and depth 2

    // Vertex color rides on the vertices: red grows left to right, in the unit of untextured bytes.
    const Vertex g[4] = {{-10, -10, 10, 0, 1, 0, 0, 0, 1},
                         {10, -10, 10, 0, 1, 1, 0, 0, 1},
                         {10, 10, 10, 0, 0, 1, 0, 0, 1},
                         {-10, 10, 10, 0, 0, 0, 0, 0, 1}};
    drawn = play(submit_mesh(make_draw(register_mesh(g, idx), material_of())));
    float lo = 1e9f, hi = -1e9f;
    for (const auto &vertex : drawn[0].vertices) {
        lo = std::min(lo, vertex.r);
        hi = std::max(hi, vertex.r);
    }
    CHECK(lo == 0.0f && std::fabs(hi - 255.0f / 128.0f) < 1e-6f);
}

void blend_modes() {
    registry_clear();
    const MeshHandle white_half = quad_mesh(10, 10, 1, 1, 1, 0.5f);
    const MeshHandle red_half = quad_mesh(10, 10, 1, 0, 0, 0.5f);
    const MeshHandle clear = quad_mesh(10, 10, 1, 1, 1, 0);
    // Opaque ignores alpha and writes it as a byte: no blend, no alpha test, every channel.
    auto drawn = play(submit_mesh(make_draw(red_half, material_of(Blend::Opaque))));
    CHECK(!drawn[0].pipeline.blend.enabled && !drawn[0].pipeline.alpha_test);
    CHECK(drawn[0].pipeline.color_mask == 15);
    // Alpha blends by the source alpha and leaves the alpha of the frame alone.
    drawn = play(submit_mesh(make_draw(white_half, material_of(Blend::Alpha))));
    const auto &alpha = drawn[0].pipeline;
    CHECK(alpha.blend.enabled && alpha.blend.equation == MOTECH_GPU_BLEND_ADD);
    CHECK(alpha.blend.source == MOTECH_GPU_FACTOR_SOURCE_ALPHA &&
          alpha.blend.destination == MOTECH_GPU_FACTOR_ONE_MINUS_SOURCE_ALPHA);
    CHECK(alpha.color_mask == 7 && alpha.alpha_test);
    CHECK(alpha.alpha_compare == MOTECH_GPU_COMPARE_GREATER && alpha.alpha_reference == 0);
    CHECK(drawn[0].vertices[0].a == 0.5f);
    // Add adds the color scaled by its alpha.
    drawn = play(submit_mesh(make_draw(red_half, material_of(Blend::Add))));
    CHECK(drawn[0].pipeline.blend.source == MOTECH_GPU_FACTOR_SOURCE_ALPHA &&
          drawn[0].pipeline.blend.destination == MOTECH_GPU_FACTOR_ONE);
    // Zero alpha still records the triangles, and the alpha test throws every fragment away.
    drawn = play(submit_mesh(make_draw(clear, material_of(Blend::Alpha))));
    CHECK(drawn.size() == 1 && drawn[0].pipeline.alpha_test && drawn[0].vertices[0].a == 0);
}

void interpolated_pose() {
    registry_clear();
    const MeshHandle wall = quad_mesh(10, 5, 0, 0, 1, 1); // 32 to 96 at the origin pose
    const MaterialHandle mat = material_of();
    MoTechPose previous{{}, motech_quat_identity()};
    MoTechPose current = previous;
    current.position.x = 2;
    // The camera moves 2 units along x between ticks: the wall moves 6.4 pixels per unit to the
    // left.
    const int probes[4] = {22, 28, 86, 92};
    const bool expect[3][4] = {
        {false, false, true, true}, {false, true, true, false}, {true, true, false, false}};
    const float alphas[3] = {0.f, 0.5f, 1.f};
    uint32_t hashes[3];
    for (int i = 0; i < 3; ++i) {
        float view[16];
        MoTechPose between{};
        CHECK(motech_interp_pose(&previous, &current, alphas[i], &between) == MOTECH_OK);
        dfs::sys::view_from_pose(between, view);
        const auto drawn = play(submit_mesh(make_draw(wall, mat, Cull::Back, 100, view)));
        hashes[i] = test::hash_draws(drawn);
        for (int p = 0; p < 4; ++p)
            CHECK(lit(drawn, probes[p], 64) == expect[i][p]);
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
    CHECK(camera.view_from(camera.newest()->tick - 1, 0.5f, half) == dfs::sys::NextView::Known);
    CHECK(std::fabs(half[12] + 1.f) < 1e-5f);
    CHECK(test::hash_draws(play(submit_mesh(make_draw(wall, mat, Cull::Back, 100, half)))) ==
          hashes[1]);

    // A step past the teleport distance never streaks: the view of the tick stays at every alpha.
    MoTechPose far_away = current;
    far_away.position.x = 5000;
    dfs::sys::view_from_pose(far_away, view);
    camera.capture(view);
    camera.tick();
    for (const float alpha : {0.5f, 1.f}) {
        CHECK(camera.view_from(camera.newest()->tick - 1, alpha, half) ==
              dfs::sys::NextView::Known);
        CHECK(test::hash_draws(play(submit_mesh(make_draw(wall, mat, Cull::Back, 100, half)))) ==
              hashes[2]);
    }
    camera.reset();
}

/** The tick the meshes of the redraw cases are drawn at. */
constexpr uint64_t kTick = 41;
/** The pictures the redraw cases show, by the field parity. */
constexpr uint32_t kFieldBase[2] = {0, 0x800};

/** Clears the whole frame, color and depth. */
GsDraw clear_draw(const GsTarget &t) {
    GsDraw draw{};
    draw.kind = GsPrimitive::Sprite;
    draw.vertex_count = 2;
    draw.vertices[1].x = draw.vertices[1].y = float(kSide);
    draw.target = t;
    return draw;
}

/** A mesh draw at the identity view that knows its tick. */
MeshDraw ticked(MeshHandle mesh, MaterialHandle material, uint64_t tick = kTick) {
    MeshDraw d = make_draw(mesh, material);
    d.tick_view.emplace();
    d.tick_view->tick = tick;
    std::copy(std::begin(kIdentity), std::end(kIdentity), std::begin(d.tick_view->view));
    return d;
}

/** Shows a field: a clear, the mesh and a sprite of the guest over it. */
sys::GpuDisplay show_field(uint64_t id, int parity = 0, bool fields = false, bool clears = true) {
    GsTarget t = frame_target();
    t.fbp = kFieldBase[parity];
    if (clears) {
        gs_gpu_draw(clear_draw(t));
    }
    gs_gpu_native_draw(id, t, GsPixelState{});
    gs_gpu_draw(guest_sprite(t, 4, 4, 12, 12).guest);
    sys::GpuDisplay shown;
    CHECK(gs_gpu_present({t.fbp, t.fbw, 0, 0, 0, kSide, kSide, fields, parity}, shown));
    return shown;
}

/** A camera moved along x since the tick of the drawing. */
LaterView moved_to(float x) {
    return [x](uint64_t, float (&view)[16]) {
        MoTechPose pose{{}, motech_quat_identity()};
        pose.position.x = x;
        dfs::sys::view_from_pose(pose, view);
        return true;
    };
}

/** Draws a display again and returns what that recorded, nothing when it was refused. */
std::vector<RecordedDraw> redrawn(sys::GpuDisplay &shown, const LaterView &later) {
    g_gpu.clear();
    return gs_gpu_redraw(shown, later) ? g_gpu.draws() : std::vector<RecordedDraw>{};
}

/** A present between two ticks draws the held frame again: the wall as the later camera sees it,
 *  the sprite of the guest where it was, and nothing of it into the target of the guest. */
void redraw_turns_the_kept_frame() {
    registry_clear();
    gs_gpu_reset();
    const MeshHandle wall = quad_mesh(10, 5, 0, 0, 1, 1); // 32 to 96, 6.4 pixels for each unit
    const MaterialHandle mat = material_of(Blend::Opaque, true, true);
    const uint64_t id = submit_mesh(ticked(wall, mat));
    (void)show_field(id); // the passes are kept from the first mesh on
    const sys::GpuDisplay held = show_field(id);
    CHECK(held.view_tick == kTick);
    release_draws_before(next_draw_id(), DrawKind::Mesh); // the frame owns its meshes
    CHECK(draw(id) == nullptr);

    sys::GpuDisplay shown = held;
    const auto drawn = redrawn(shown, moved_to(2));
    CHECK(shown.target != held.target && shown.source.w == held.source.w);
    CHECK(g_gpu.size_of(shown.target).width == g_gpu.size_of(held.target).width);
    const auto passes = g_gpu.of(MOTECH_GPU_PASS);
    CHECK(passes.size() == 1 && passes[0].as.pass.color == shown.target);
    CHECK(passes[0].as.pass.clears_color && passes[0].as.pass.clears_depth);
    CHECK(drawn.size() == 2);
    // The wall moved 12.8 pixels to the left and the sprite did not.
    CHECK(lit({drawn[0]}, 22, 64) && !lit({drawn[0]}, 86, 64));
    CHECK(lit({drawn[1]}, 5, 5) && !lit({drawn[1]}, 13, 13));

    // Each present starts from the frame of the tick and never from the present before.
    sys::GpuDisplay again = held;
    const auto third = redrawn(again, moved_to(-2));
    CHECK(third.size() == 2 && again.target == shown.target);
    CHECK(lit({third[0]}, 105, 64) && !lit({third[0]}, 42, 64));
    CHECK(gs_gpu_counters().redraws == 2);

    // A view that did not move, or that nobody knows, keeps the picture of the guest.
    sys::GpuDisplay same = held;
    CHECK(redrawn(same, moved_to(0)).empty() && same.target == held.target);
    CHECK(redrawn(same, [](uint64_t, float (&)[16]) { return false; }).empty());
}

/** A mesh out of view at the tick has no draw there and comes in with the later camera. */
void redraw_brings_a_mesh_into_view() {
    registry_clear();
    gs_gpu_reset();
    const MeshHandle behind = quad_mesh(-10, 5, 1, 1, 1, 1);
    const uint64_t id = submit_mesh(ticked(behind, material_of()));
    (void)show_field(id);
    sys::GpuDisplay held = show_field(id);
    const LaterView back = [](uint64_t, float (&view)[16]) {
        MoTechPose pose{{}, motech_quat_identity()};
        pose.position.z = -20;
        dfs::sys::view_from_pose(pose, view);
        return true;
    };
    const auto drawn = redrawn(held, back);
    CHECK(drawn.size() == 2 && lit({drawn[0]}, 64, 64) && lit({drawn[1]}, 5, 5));
}

/** Two woven fields are both drawn again, each from the view of its own tick. */
void redraw_weaves_both_fields() {
    registry_clear();
    gs_gpu_reset();
    const MeshHandle wall = quad_mesh(10, 5, 0, 0, 1, 1);
    const MaterialHandle mat = material_of();
    const uint64_t ids[2] = {submit_mesh(ticked(wall, mat)),
                             submit_mesh(ticked(wall, mat, kTick + 1))};
    for (int field = 0; field < 3; ++field) {
        (void)show_field(ids[field % 2], field % 2, true);
    }
    const sys::GpuDisplay held = show_field(ids[1], 1, true);
    CHECK(held.other_field != MOTECH_GPU_NO_NAME && held.view_tick == kTick + 1);
    std::vector<uint64_t> asked;
    sys::GpuDisplay shown = held;
    const auto drawn = redrawn(shown, [&asked](uint64_t tick, float (&view)[16]) {
        asked.push_back(tick);
        return moved_to(2)(tick, view);
    });
    CHECK(drawn.size() == 4 && (asked == std::vector<uint64_t>{kTick + 1, kTick + 1, kTick} ||
                                asked == std::vector<uint64_t>{kTick + 1, kTick}));
    CHECK(shown.target != held.target && shown.other_field != held.other_field);
    CHECK(shown.target != shown.other_field);
}

/** A frame is not drawn again when it did not start with a clear, when it is too old or when what
 * it needs is gone. A frame without such a mesh is not kept at all. */
void redraw_refuses_what_is_not_kept() {
    registry_clear();
    gs_gpu_reset();
    const MeshHandle wall = quad_mesh(10, 5, 0, 0, 1, 1);
    const MaterialHandle mat = material_of();
    const uint64_t id = submit_mesh(ticked(wall, mat));
    for (int field = 0; field < 8; ++field) {
        sys::GpuDisplay open = show_field(id, 0, false, false);
        CHECK(open.view_tick == 0 && redrawn(open, moved_to(2)).empty());
    }
    sys::GpuDisplay old = show_field(id);
    CHECK(old.view_tick == kTick && !redrawn(old, moved_to(2)).empty());
    old = show_field(id);
    for (int field = 0; field < 3; ++field) {
        (void)show_field(id);
    }
    sys::GpuDisplay kept = old;
    CHECK(!redrawn(kept, moved_to(2)).empty());
    (void)show_field(id);
    CHECK(redrawn(old, moved_to(2)).empty());

    sys::GpuDisplay lost = show_field(id);
    registry_clear();
    CHECK(redrawn(lost, moved_to(2)).empty());
    const uint64_t plain = submit_mesh(make_draw(quad_mesh(10, 5, 0, 0, 1, 1), material_of()));
    CHECK(show_field(plain).view_tick == 0);
}

/** A resident mesh is uploaded once and placed by every later picture, in the tint and the range of
 *  its draw, and covers what the same mesh does when it is placed here. */
void resident_meshes_stay_on_the_device() {
    registry_clear();
    gs_gpu_reset();
    MeshDraw wall = ticked(quad_mesh(10, 5, 1, 1, 1, 1), material_of());
    wall.cull = Cull::None;
    const auto pixels = [](const std::vector<RecordedDraw> &draws) {
        return std::array{lit(draws, 33, 64), lit(draws, 95, 64), lit(draws, 31, 64),
                          lit(draws, 97, 64)};
    };
    const auto placed_here = play(submit_mesh(wall));
    wall.resident = true;
    wall.tint = {0.5f, 0.25f, 0, 1};
    gs_gpu_reset();
    g_gpu.clear();
    const uint64_t id = submit_mesh(wall);
    for (int field = 0; field < 3; ++field) {
        (void)show_field(id);
    }
    CHECK(g_gpu.of(MOTECH_GPU_CREATE_MESH).size() == 1);
    std::vector<RecordedDraw> placed;
    for (const RecordedDraw &d : g_gpu.draws()) {
        if (d.placed) {
            placed.push_back(d);
        }
    }
    CHECK(placed.size() == 3 && placed[0].vertices.size() == 6);
    CHECK(pixels({placed.back()}) == pixels(placed_here));
    const MoTechGpuVertex &v = placed.back().vertices.front();
    const float full = placed_here.front().vertices.front().r;
    CHECK(v.r == full * 0.5f && v.g == full * 0.25f && v.b == 0);

    // A later view moves it without another upload.
    sys::GpuDisplay held = show_field(id);
    const auto moved = redrawn(held, moved_to(2));
    CHECK(moved.size() == 2 && moved[0].placed && lit({moved[0]}, 22, 64));
    CHECK(!lit({moved[0]}, 86, 64) && g_gpu.of(MOTECH_GPU_CREATE_MESH).empty());

    // Half of it, and what cannot be drawn.
    wall.first_index = 3;
    wall.index_count = 3;
    const auto half = play(submit_mesh(wall));
    CHECK(half.size() == 1 && half[0].vertices.size() == 3);
    wall.index_count = 4;
    CHECK(submit_mesh(wall) == 0);
    wall.index_count = 6;
    CHECK(submit_mesh(wall) == 0);
    wall.first_index = wall.index_count = 0;
    wall.cull = Cull::Back;
    CHECK(submit_mesh(wall) == 0);
    wall.cull = Cull::None;
    wall.model[0] = std::nanf("");
    CHECK(play(submit_mesh(wall)).empty());
    registry_clear();
    g_gpu.clear();
    (void)show_field(submit_mesh(make_draw(quad_mesh(10, 5, 0, 0, 1, 1), material_of())));
    CHECK(g_gpu.of(MOTECH_GPU_DESTROY_MESH).size() == 1);
}

/** A mesh is let go once the last frame that shows it is, though the room of its pass is reused. */
void redraw_lets_old_meshes_go() {
    registry_clear();
    gs_gpu_reset();
    const MaterialHandle mat = material_of();
    const uint64_t first = submit_mesh(ticked(quad_mesh(10, 5, 0, 0, 1, 1), mat));
    const std::weak_ptr<const NativeDraw> seen = share_draw(first);
    (void)show_field(first);
    (void)show_field(first);
    release_draws_before(next_draw_id(), DrawKind::Mesh);
    CHECK(!seen.expired());
    const uint64_t next = submit_mesh(ticked(quad_mesh(20, 5, 0, 0, 1, 1), mat, kTick + 1));
    for (int field = 0; field < 4; ++field) {
        CHECK(!seen.expired());
        (void)show_field(next);
    }
    CHECK(seen.expired());
}

/** The mark of a world seen at a tick with the camera of make_draw. */
uint64_t world_mark(uint64_t tick = kTick) {
    const MeshDraw seen = ticked(kNoMesh, kNoMaterial, tick);
    WorldMark mark{*seen.tick_view, {}, 1, 100};
    std::copy(std::begin(seen.view_projection), std::end(seen.view_projection),
              std::begin(mark.view_projection));
    return submit_mark(mark);
}

/** A triangle of the guest as its vector unit projects it: screen pixels, the guest depth and one
 *  over w as q. */
GsDraw guest_triangle(const GsTarget &t, const float (&points)[3][3]) {
    GsDraw draw{};
    draw.kind = GsPrimitive::Triangle;
    draw.vertex_count = 3;
    draw.gouraud = true;
    draw.target = t;
    draw.state.zte = true;
    draw.state.ztst = 2;
    draw.state.colclamp = true;
    for (int i = 0; i < 3; ++i) {
        const float *p = points[i];
        const float depth = 100.0f / 99.0f - 100.0f / (99.0f * p[2]);
        GsVertex &v = draw.vertices[i];
        v.x = 64.0f + 64.0f * p[0] / p[2];
        v.y = 64.0f - 64.0f * p[1] / p[2];
        v.z = uint32_t(65535.0f - 65534.0f * depth);
        v.r = v.g = v.b = v.a = 128.0f;
        v.q = 1.0f / p[2];
        v.s = 0.5f * v.q;
    }
    return draw;
}

/** What the guest draws of the world lands where a native mesh of the same points does in the later
 *  view, with the same depth, and what comes after the still mark does not move. */
void redraw_moves_the_world_of_the_guest() {
    registry_clear();
    gs_gpu_reset();
    const float points[3][3] = {{-5, -5, 10}, {5, -5, 10}, {5, 5, 40}};
    std::vector<Vertex> corners;
    for (const auto &p : points) {
        corners.push_back({p[0], p[1], p[2]});
    }
    MeshDraw beside = ticked(register_mesh(corners), material_of(Blend::Opaque, true, true));
    beside.cull = Cull::None;
    beside.guest_depth = GuestDepth{65535.0f, 65534.0f};
    const uint64_t mesh = submit_mesh(beside), world = world_mark(), still = submit_mark({});
    const GsTarget t = frame_target();
    sys::GpuDisplay held;
    for (int field = 0; field < 2; ++field) {
        gs_gpu_draw(clear_draw(t));
        gs_gpu_native_draw(mesh, t, GsPixelState{});
        gs_gpu_native_draw(world, t, GsPixelState{});
        gs_gpu_draw(guest_triangle(t, points));
        gs_gpu_native_draw(still, t, GsPixelState{});
        gs_gpu_draw(guest_triangle(t, points));
        CHECK(gs_gpu_present({t.fbp, t.fbw, 0, 0, 0, kSide, kSide, false, 0}, held));
    }
    CHECK(held.view_tick == kTick);
    const LaterView later = [](uint64_t, float (&view)[16]) {
        MoTechPose pose{{}, motech_quat_identity()};
        pose.position.x = 1;
        pose.position.z = 2;
        pose.rotation.y = std::sin(0.05f);
        pose.rotation.w = std::cos(0.05f);
        dfs::sys::view_from_pose(pose, view);
        return true;
    };
    std::vector<MoTechGpuVertex> native, moved, stood;
    for (const RecordedDraw &d : redrawn(held, later)) {
        if (d.pipeline.space == MOTECH_GPU_SPACE_CLIP) {
            native = d.vertices;
        } else {
            for (const MoTechGpuVertex &v : d.vertices) {
                (moved.size() < 3 ? moved : stood).push_back(v);
            }
        }
    }
    CHECK(native.size() == 3 && moved.size() == 3 && stood.size() == 3);
    const GsDraw before = guest_triangle(t, points);
    for (size_t i = 0; i < 3 && native.size() == 3 && moved.size() == 3 && stood.size() == 3; ++i) {
        const test::Screen at = test::to_screen(native[i], MOTECH_GPU_SPACE_CLIP, kSide, kSide);
        CHECK(std::fabs(at.x - double(moved[i].x)) < 0.02 &&
              std::fabs(at.y - double(moved[i].y)) < 0.02);
        CHECK(std::fabs(moved[i].x - before.vertices[i].x) > 1.0f);
        CHECK(std::fabs(moved[i].q * native[i].w - 1.0f) < 1e-3f);
        CHECK(std::fabs(moved[i].s / moved[i].q - 0.5f) < 1e-3f);
        CHECK(stood[i].x == before.vertices[i].x && stood[i].y == before.vertices[i].y);
    }
}

/** A guest triangle that reaches behind the later camera is cut at the near plane, and one wholly
 *  behind it is gone. */
void redraw_cuts_the_world_at_the_near_plane() {
    registry_clear();
    gs_gpu_reset();
    const float floor[3][3] = {{-1, -1, 2}, {1, -1, 2}, {0, -1, 30}};
    const float close[3][3] = {{-1, -1, 2}, {1, -1, 2}, {0, 1, 3}};
    const uint64_t world = world_mark();
    const GsTarget t = frame_target();
    for (const bool gone : {false, true}) {
        sys::GpuDisplay held;
        for (int field = 0; field < 2; ++field) {
            gs_gpu_draw(clear_draw(t));
            gs_gpu_native_draw(world, t, GsPixelState{});
            gs_gpu_draw(guest_triangle(t, gone ? close : floor));
            CHECK(gs_gpu_present({t.fbp, t.fbw, 0, 0, 0, kSide, kSide, false, 0}, held));
        }
        const auto drawn = redrawn(held, [](uint64_t, float (&view)[16]) {
            MoTechPose pose{{}, motech_quat_identity()};
            pose.position.z = 5;
            dfs::sys::view_from_pose(pose, view);
            return true;
        });
        CHECK(drawn.size() == (gone ? 0u : 1u));
        for (const RecordedDraw &d : drawn) {
            CHECK(d.vertices.size() == 3); // one corner is left in front, so the cut is a triangle
            for (const MoTechGpuVertex &v : d.vertices) {
                CHECK(std::isfinite(v.x) && std::isfinite(v.y) && v.q > 0 && v.z >= 0);
            }
        }
    }
}

/** The live camera turns from one tick to the next. Each picture between them draws the world of
 * the guest where the presented view puts it, and the HUD where it was. */
void redraw_follows_the_presented_view() {
    registry_clear();
    gs_gpu_reset();
    constexpr float kTurn = 0.2f;
    const auto turn = [](float yaw, float (&view)[16]) {
        MoTechPose pose{{}, motech_quat_identity()};
        pose.rotation.y = std::sin(yaw / 2);
        pose.rotation.w = std::cos(yaw / 2);
        dfs::sys::view_from_pose(pose, view);
    };
    auto &camera = dfs::sys::live_camera();
    camera.reset();
    camera.capture(kIdentity);
    camera.tick();
    const uint64_t tick = camera.newest()->tick;
    const float points[3][3] = {{-5, -5, 10}, {5, -5, 10}, {5, 5, 40}};
    const uint64_t world = world_mark(tick), still = submit_mark({});
    const GsTarget t = frame_target();
    sys::GpuDisplay held;
    for (int field = 0; field < 2; ++field) {
        gs_gpu_draw(clear_draw(t));
        gs_gpu_native_draw(world, t, GsPixelState{});
        gs_gpu_draw(guest_triangle(t, points));
        gs_gpu_native_draw(still, t, GsPixelState{});
        gs_gpu_draw(guest_triangle(t, points));
        CHECK(gs_gpu_present({t.fbp, t.fbw, 0, 0, 0, kSide, kSide, false, 0}, held));
    }
    CHECK(held.view_tick == tick);
    float view[16];
    turn(kTurn, view);
    camera.capture(view);
    camera.tick();
    const GsDraw before = guest_triangle(t, points);
    for (const float alpha : {0.25f, 0.5f, 0.75f, 1.0f}) {
        const PictureAlpha placed(alpha);
        sys::GpuDisplay shown = held;
        std::vector<MoTechGpuVertex> drawn;
        for (const RecordedDraw &d : redrawn(shown, interpolated_view)) {
            drawn.insert(drawn.end(), d.vertices.begin(), d.vertices.end());
        }
        CHECK(drawn.size() == 6 && shown.target != held.target);
        turn(kTurn * alpha, view);
        for (size_t i = 0; i < 3 && drawn.size() == 6; ++i) {
            const float *p = points[i];
            const float x = p[0] * view[0] + p[1] * view[4] + p[2] * view[8];
            const float z = p[0] * view[2] + p[1] * view[6] + p[2] * view[10];
            CHECK(std::fabs(drawn[i].x - (64.0f + 64.0f * x / z)) < 0.05f);
            CHECK(std::fabs(drawn[i].x - before.vertices[i].x) > 1.0f);
            CHECK(drawn[i + 3].x == before.vertices[i].x && drawn[i + 3].y == before.vertices[i].y);
        }
    }
    CHECK(camera.newest()->tick == tick + 1);
    camera.reset();
}

int test_main(int argc, char **argv) {
    CaseGroup cases(argc, argv);
    sys::set_gpu_enqueue_hook(serve);
    cases.run("dedup", dedup);
    cases.run_heavy("unlimited_growth", unlimited_growth);
    cases.run("clipping", clipping);
    cases.run("culling", culling);
    cases.run("depth_against_guest", depth_against_guest);
    cases.run("order_with_guest", order_with_guest);
    cases.run("textures_and_scissor", textures_and_scissor);
    cases.run("perspective_interpolation", perspective_interpolation);
    cases.run("blend_modes", blend_modes);
    cases.run("interpolated_pose", interpolated_pose);
    cases.run("redraw_turns_the_kept_frame", redraw_turns_the_kept_frame);
    cases.run("redraw_brings_a_mesh_into_view", redraw_brings_a_mesh_into_view);
    cases.run("redraw_weaves_both_fields", redraw_weaves_both_fields);
    cases.run("redraw_refuses_what_is_not_kept", redraw_refuses_what_is_not_kept);
    cases.run("resident_meshes_stay_on_the_device", resident_meshes_stay_on_the_device);
    cases.run("redraw_lets_old_meshes_go", redraw_lets_old_meshes_go);
    cases.run("redraw_moves_the_world_of_the_guest", redraw_moves_the_world_of_the_guest);
    cases.run("redraw_cuts_the_world_at_the_near_plane", redraw_cuts_the_world_at_the_near_plane);
    cases.run("redraw_follows_the_presented_view", redraw_follows_the_presented_view);
    sys::set_gpu_enqueue_hook(nullptr);
    return 0;
}
} // namespace

int main(int argc, char **argv) {
    test_begin();
    const int status = test_main(argc, argv);
    return test_finish() != 0 ? 1 : status;
}
