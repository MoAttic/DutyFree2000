// SPDX-License-Identifier: GPL-3.0-or-later
// The native world seam: ob chunk lifting with deduplication and bounds safety, interpolated
// entity and camera poses recorded through submit_mesh and gs_gpu_native_draw onto a recording
// device, teleport snap on a cut, and the Hor plus widening at 16 by 9 and 21 by 9. The recorded
// triangles are probed for the pixel centers they cover. No pixel is stored.
#include "dfs_check.h"
#include "gpu_recorder.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "renderer/r_gs_gpu.h"
#include "renderer/r_native.h"
#include "renderer/r_world.h"
#include "sys/sys_interp.h"
#include "sys/sys_public.h"

using namespace dfs::renderer;

namespace {
dfs::test::RecordingGpu g_gpu;
/** What the scene has recorded since target(), probed by pixel() and hashed by frame_hash(). */
std::vector<dfs::test::RecordedDraw> g_drawn;
/** The frame is 128 by 128 pixels and the probes are in those pixels. */
constexpr int kSide = 128;

/** Replays every list at once, as the device thread does. */
void serve() {
    (void)dfs::sys::gpu_service(g_gpu);
}

/** The scissor box of the frame. */
GsTarget frame_target() {
    GsTarget t{};
    t.zpsm = 0x30;
    t.fbw = 2;
    t.zbp = 0x1000;
    t.sx1 = kSide - 1;
    t.sy1 = kSide - 1;
    return t;
}

/** The display of the frame, which also makes the target the whole frame high. */
GsDisplay frame_display() {
    const GsTarget t = frame_target();
    return GsDisplay{t.fbp, t.fbw, 0, 0, 0, kSide, kSide, false, 0};
}
} // namespace

/** Starts a scene: a fresh bridge with the frame target made and nothing recorded. */
static void target() {
    gs_gpu_reset();
    dfs::sys::GpuDisplay shown;
    CHECK(gs_gpu_present(frame_display(), shown));
    g_gpu.clear();
    g_drawn.clear();
}

/** Records the native draw into the frame and reads back what the device replayed. */
static void play(uint64_t id) {
    gs_gpu_native_draw(id, frame_target(), GsPixelState{});
    dfs::sys::GpuDisplay shown;
    CHECK(gs_gpu_present(frame_display(), shown));
    g_drawn = g_gpu.draws();
}

/** Says whether the recorded triangles cover the center of the pixel, as 0 or 1. */
static uint32_t pixel(int x, int y) {
    return dfs::test::any_covers(g_drawn, kSide, kSide, x, y) ? 1u : 0u;
}

/** Hashes the recorded triangles, so two scenes compare equal or not. */
static uint32_t frame_hash() {
    return dfs::test::hash_draws(g_drawn);
}

// The first and last lit column on one row, or -1 for none.
static void span(int row, int &first, int &last) {
    first = last = -1;
    for (int x = 0; x < 128; ++x)
        if (pixel(x, row)) {
            if (first < 0)
                first = x;
            last = x;
        }
}

using Bytes = std::vector<uint8_t>;

static void put32(Bytes &b, uint32_t v) {
    uint8_t raw[4];
    std::memcpy(raw, &v, 4);
    b.insert(b.end(), raw, raw + 4);
}
static void put_float(Bytes &b, float f) {
    uint32_t v;
    std::memcpy(&v, &f, 4);
    put32(b, v);
}
static void put_packet(Bytes &b, uint32_t flags) {
    put32(b, flags);
    put32(b, 0), put32(b, 0), put32(b, 0);
}
static void put_vertex(Bytes &b, float x, float y, float z) {
    put_float(b, x), put_float(b, y), put_float(b, z);
}
static void put_strip(Bytes &b, float base, int count) {
    for (int i = 0; i < count; ++i)
        put_vertex(b, base + float(i), float(i & 1), base * 2);
}

static void ob_lift() {
    registry_clear();
    // Two equal four vertex strips and a different triangle that ends the chunk, after one packet
    // of the same layout at index 1 that the lift starts past.
    Bytes packets, vertices;
    put_packet(packets, 0x8000 | 1); // packet 0 belongs to something else
    put_packet(packets, 4);
    put_packet(packets, 4);
    put_packet(packets, 0x8000 | 3);
    put_vertex(vertices, 9, 9, 9);
    put_strip(vertices, 1, 4);
    put_strip(vertices, 1, 4);
    put_strip(vertices, 7, 3);
    const ObChunk chunk = lift_ob_chunk(packets, vertices, 1, 1);
    CHECK(chunk.complete && chunk.packets == 3 && chunk.skipped == 0);
    CHECK(chunk.meshes.size() == 2 && chunk.meshes[0] != chunk.meshes[1] && mesh_count() == 2);
    const Mesh *m = mesh(chunk.meshes[0]);
    CHECK(m && m->vertices.size() == 4 && m->indices.size() == 6);
    CHECK(m && m->indices[0] == 0 && m->indices[3] == 2 && m->indices[4] == 1 &&
          m->indices[5] == 3); // the strip alternates its winding
    CHECK(chunk.bounds_min[0] == 1 && chunk.bounds_max[0] == 9 && chunk.bounds_min[1] == 0 &&
          chunk.bounds_max[1] == 1 && chunk.bounds_min[2] == 2 && chunk.bounds_max[2] == 14);
    // A second lift of the same bytes registers nothing new.
    const ObChunk again = lift_ob_chunk(packets, vertices, 1, 1);
    CHECK(again.meshes == chunk.meshes && mesh_count() == 2);

    // Short strips and non finite vertices are skipped, and the lift goes on.
    Bytes p2, v2;
    put_packet(p2, 2);
    put_packet(p2, 3);
    put_packet(p2, 0x8000 | 3);
    put_strip(v2, 1, 2);
    put_vertex(v2, std::nanf(""), 0, 0), put_vertex(v2, 1, 0, 0), put_vertex(v2, 0, 1, 0);
    put_strip(v2, 20, 3);
    const ObChunk rough = lift_ob_chunk(p2, v2, 0, 0);
    CHECK(rough.complete && rough.packets == 3 && rough.skipped == 2 && rough.meshes.size() == 1);

    // Bounds safety: nothing reads outside the buffers.
    const size_t before = mesh_count();
    CHECK(!lift_ob_chunk({}, {}, 0, 0).complete);
    CHECK(!lift_ob_chunk(packets, vertices, 4, 0).complete);           // packet index past the end
    CHECK(!lift_ob_chunk(packets, vertices, 0xffffffffu, 0).complete); // 64 bit offset, no wrap
    CHECK(!lift_ob_chunk(packets, vertices, 1, 0xffffffffu).complete);
    CHECK(lift_ob_chunk(packets, vertices, 1, 0xffffffffu).meshes.empty());
    Bytes torn(packets.begin(), packets.begin() + 3 * 16 - 4); // the last packet is cut short
    CHECK(!lift_ob_chunk(torn, vertices, 1, 1).complete);
    CHECK(lift_ob_chunk(torn, vertices, 1, 1).meshes.size() == 1);
    Bytes cut_vertices(vertices.begin(), vertices.end() - 12 * 3 + 5); // the last strip is torn
    const ObChunk cut = lift_ob_chunk(packets, cut_vertices, 1, 1);
    CHECK(!cut.complete && cut.meshes.size() == 1);
    Bytes endless; // no end flag, so the lift ends at the buffer
    for (int i = 0; i < 100; ++i)
        put_packet(endless, 0);
    CHECK(!lift_ob_chunk(endless, {}, 0, 0).complete);
    Bytes huge; // 32767 vertices claimed over 3 stored
    put_packet(huge, 0x8000 | 0x7fff);
    CHECK(!lift_ob_chunk(huge, vertices, 0, 0).complete);
    CHECK(mesh_count() >= before);

    // No fixed count: a chunk of 3000 distinct packets, past any small table, lifts whole.
    registry_clear();
    Bytes many_p, many_v;
    constexpr int kPackets = 3000;
    for (int i = 0; i < kPackets; ++i) {
        put_packet(many_p, (i == kPackets - 1 ? 0x8000u : 0u) | 3);
        put_strip(many_v, float(i) * 3, 3);
    }
    const ObChunk many = lift_ob_chunk(many_p, many_v, 0, 0);
    CHECK(many.complete && many.meshes.size() == kPackets && mesh_count() == kPackets);
    registry_clear();
}

static dfs::sys::Pose at_x(float x, float z = 0) {
    dfs::sys::Pose p;
    p.pos[0] = x, p.pos[2] = z;
    return p;
}

static void set_camera(const dfs::sys::Pose &a, const dfs::sys::Pose &b) {
    auto &camera = dfs::sys::live_camera();
    camera.reset();
    float view[16];
    dfs::sys::view_from_pose(a, view);
    camera.capture(view);
    camera.tick();
    dfs::sys::view_from_pose(b, view);
    camera.capture(view);
    camera.tick();
}

static MeshHandle wall(float half) {
    const Vertex v[4] = {{-half, -half, 0, 0, 1, 1, 1, 1, 1},
                         {half, -half, 0, 1, 1, 1, 1, 1, 1},
                         {half, half, 0, 1, 0, 1, 1, 1, 1},
                         {-half, half, 0, 0, 0, 1, 1, 1, 1}};
    const uint32_t i[6] = {0, 1, 2, 0, 2, 3};
    return register_mesh(v, i);
}

static float aspect(int w, int h) {
    return dfs::sys::view_aspect_scale({w, h}, true);
}

static void frames_at_alphas() {
    registry_clear();
    WorldScene scene;
    float proj[16];
    hor_plus_projection(1, 60, 1, 100, proj);
    scene.bind(1, wall(3), kNoMaterial, Cull::None);
    scene.commit(1, at_x(0, 10));
    scene.commit(1, at_x(0, 10)); // the wall stands still, the camera moves
    set_camera(at_x(0), at_x(2));
    const float alphas[5] = {0.f, 0.25f, 0.5f, 0.75f, 1.f};
    uint32_t hashes[5];
    int first[5], last[5];
    for (int i = 0; i < 5; ++i) {
        const WorldRender r = render_interpolated_world(alphas[i], proj, scene);
        CHECK(r.draws == 1 && r.first_id != 0);
        target();
        play(r.first_id);
        hashes[i] = frame_hash();
        span(64, first[i], last[i]);
        CHECK(first[i] > 0 && last[i] < 127);
    }
    for (int i = 0; i < 5; ++i)
        for (int j = i + 1; j < 5; ++j)
            CHECK(hashes[i] != hashes[j]);
    // The camera goes right, so the wall slides left by the same step each time.
    for (int i = 1; i < 5; ++i)
        CHECK(first[i] < first[i - 1] && last[i] < last[i - 1]);
    // An entity moves with a still camera and draws the same blend.
    WorldScene mover;
    mover.bind(5, wall(3), kNoMaterial, Cull::None);
    mover.commit(5, at_x(0, 10));
    mover.commit(5, at_x(-2, 10));
    set_camera(at_x(0), at_x(0));
    int previous = 0, current = 0, lasts;
    for (int i = 0; i < 2; ++i) {
        const WorldRender r = render_interpolated_world(i ? 1.f : 0.f, proj, mover);
        CHECK(r.draws == 1);
        target();
        play(r.first_id);
        span(64, i ? current : previous, lasts);
    }
    CHECK(current < previous);

    // Nothing changed between ticks, an inactive entity, no entity mesh and no camera draw nothing.
    WorldScene idle;
    idle.bind(2, wall(3), kNoMaterial, Cull::None);
    idle.commit(2, at_x(0, 10));
    idle.commit(2, at_x(0, 10));
    set_camera(at_x(1), at_x(1));
    CHECK(render_interpolated_world(0.5f, proj, idle).draws == 0);
    mover.set_active(5, false);
    CHECK(render_interpolated_world(0.5f, proj, mover).draws == 0);
    dfs::sys::live_camera().reset();
    mover.set_active(5, true);
    CHECK(render_interpolated_world(0.5f, proj, mover).draws == 0);
    CHECK(mover.remove(5) && !mover.remove(5) && mover.size() == 0);
    dfs::sys::live_camera().reset();
}

static void teleport_snap() {
    registry_clear();
    float proj[16];
    hor_plus_projection(1, 60, 1, 100, proj);
    // A step past the teleport distance is the current pose at any alpha.
    WorldScene far_scene;
    far_scene.commit(1, at_x(0));
    far_scene.commit(1, at_x(5000));
    dfs::sys::Pose pose;
    CHECK(far_scene.pose_at(1, 0.f, pose) && pose.pos[0] == 5000);
    CHECK(far_scene.pose_at(1, 0.5f, pose) && pose.pos[0] == 5000);
    CHECK(!far_scene.pose_at(2, 0.5f, pose));

    // A cut flag snaps a short move, and the same move without it blends.
    uint32_t cut_hash[3], blend_hash[3];
    const float alphas[3] = {0.25f, 0.75f, 1.f};
    for (int cut = 0; cut < 2; ++cut) {
        WorldScene scene;
        scene.bind(3, wall(3), kNoMaterial, Cull::None);
        scene.commit(3, at_x(-3, 10));
        scene.commit(3, at_x(3, 10), cut != 0);
        set_camera(at_x(0), at_x(0));
        for (int i = 0; i < 3; ++i) {
            const WorldRender r = render_interpolated_world(alphas[i], proj, scene);
            CHECK(r.draws == 1);
            target();
            play(r.first_id);
            (cut ? cut_hash : blend_hash)[i] = frame_hash();
        }
    }
    CHECK(cut_hash[0] == cut_hash[1] && cut_hash[1] == cut_hash[2]);
    CHECK(blend_hash[0] != blend_hash[1] && blend_hash[1] != blend_hash[2]);
    CHECK(blend_hash[2] == cut_hash[2]); // alpha 1 agrees either way
    // A first sighting snaps too: no previous pose to blend from.
    WorldScene fresh;
    fresh.commit(9, at_x(4));
    CHECK(fresh.pose_at(9, 0.f, pose) && pose.pos[0] == 4);

    // The live camera snaps on its own cut.
    auto &camera = dfs::sys::live_camera();
    camera.reset();
    float view[16];
    dfs::sys::view_from_pose(at_x(0), view);
    camera.capture(view);
    camera.tick();
    dfs::sys::view_from_pose(at_x(2), view);
    camera.capture(view);
    camera.tick(true);
    CHECK(camera.pose_at(0.f, pose) && pose.pos[0] == 2);
    camera.reset();
}

// Outputs of arbitrary shape widen the world view by the same rule and keep the Hor plus ratio.
static void odd_output_widening() {
    const int sizes[3][2] = {{20000, 10984}, {1337, 777}, {419, 1999}};
    for (const auto &size : sizes) {
        const float shape = float(size[0]) / float(size[1]);
        const float held =
            shape < 16.f / 9.f ? 16.f / 9.f : (shape > 32.f / 9.f ? 32.f / 9.f : shape);
        const float scale = aspect(size[0], size[1]);
        CHECK(std::fabs(scale - held * 0.75f) < 2e-2f);
        float proj[16];
        hor_plus_projection(scale, 60, 1, 100, proj);
        CHECK(std::fabs(proj[0] * scale * 4.f / 3.f - proj[5]) < 1e-4f);
    }
}

static void widening() {
    registry_clear();
    const float scales[3] = {dfs::sys::view_aspect_scale({1440, 1080}, false), aspect(1920, 1080),
                             aspect(2520, 1080)};
    CHECK(std::fabs(scales[0] - 1.f) < 1e-4f && std::fabs(scales[1] - 4.f / 3.f) < 1e-4f &&
          std::fabs(scales[2] - 7.f / 4.f) < 1e-3f);
    int widths[3];
    bool side_visible[3];
    for (int i = 0; i < 3; ++i) {
        float proj[16];
        hor_plus_projection(scales[i], 60, 1, 100, proj);
        // A square wall dead ahead, and a narrow one off to the right that only a wider view sees.
        CHECK(std::fabs(proj[0] * scales[i] * 4.f / 3.f - proj[5]) < 1e-4f); // Hor plus: y holds
        WorldScene scene;
        scene.bind(1, wall(3), kNoMaterial, Cull::None);
        scene.bind(2, wall(1), kNoMaterial, Cull::None);
        scene.commit(1, at_x(0, 10));
        scene.commit(1, at_x(0, 10));
        scene.commit(2, at_x(10, 10));
        scene.commit(2, at_x(10, 10.001f));
        set_camera(at_x(0), at_x(0));
        const WorldRender r = render_interpolated_world(0.5f, proj, scene);
        CHECK(r.draws == 2);
        target();
        for (uint64_t id = r.first_id; id < r.first_id + r.draws; ++id)
            play(id);
        int a, b;
        span(64, a, b);
        // The first lit run is the center wall, the right edge belongs to the side wall.
        int run_end = a;
        while (run_end < 127 && pixel(run_end + 1, 64))
            ++run_end;
        widths[i] = run_end - a + 1;
        side_visible[i] = b > run_end + 1;
        // The vertical extent does not change with the width of the view.
        int top = 0;
        while (top < 128 && !pixel(64, top))
            ++top;
        CHECK(top > 20 && top < 40);
    }
    CHECK(widths[0] > widths[1] && widths[1] > widths[2]);
    CHECK(!side_visible[0] && side_visible[1] && side_visible[2]);
    dfs::sys::live_camera().reset();
}

static void matrices_and_callback() {
    // A model matrix for a row vector takes the local origin to the pose position.
    dfs::sys::Pose p = at_x(1, 2);
    p.pos[1] = 3;
    float m[16];
    model_from_pose(p, m);
    CHECK(m[12] == 1 && m[13] == 3 && m[14] == 2 && m[15] == 1 && m[0] == 1 && m[5] == 1);
    // The view and the model of one pose cancel.
    float view[16];
    dfs::sys::view_from_pose(p, view);
    float world[4] = {m[12], m[13], m[14], 1}, eye[3];
    for (int c = 0; c < 3; ++c) {
        eye[c] = 0;
        for (int k = 0; k < 4; ++k)
            eye[c] += world[k] * view[k * 4 + c];
    }
    CHECK(std::fabs(eye[0]) < 1e-5f && std::fabs(eye[1]) < 1e-5f && std::fabs(eye[2]) < 1e-5f);
    // Out of range inputs fall back instead of dividing by zero.
    float proj[16];
    hor_plus_projection(0, 0, 1, 100, proj);
    CHECK(std::isfinite(proj[0]) && proj[0] > 0 && std::fabs(proj[5] - 1.7320508f) < 1e-4f);

    int calls = 0;
    double seen = -1;
    CHECK(!world_callback_active());
    run_world_callback(0.5); // harmless with none set
    set_world_callback([&](double alpha) {
        ++calls;
        seen = alpha;
    });
    CHECK(world_callback_active());
    run_world_callback(0.25);
    CHECK(calls == 1 && seen == 0.25);
    set_world_callback({});
    run_world_callback(0.75);
    CHECK(!world_callback_active() && calls == 1);
}

static int test_main() {
    dfs::sys::set_gpu_enqueue_hook(serve);
    ob_lift();
    frames_at_alphas();
    teleport_snap();
    widening();
    odd_output_widening();
    matrices_and_callback();
    dfs::sys::set_gpu_enqueue_hook(nullptr);
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
