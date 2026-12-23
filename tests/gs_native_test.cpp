// SPDX-License-Identifier: GPL-3.0-or-later
// The GS packet id seam: native draws placed in the GIF stream by id reach the renderer bridge in
// order with the guest draws, replay cleanly, follow the scissor and the frame mask, and take no
// fixed count. A recording device replays what the bridge queued.
#include "dfs_check.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "gs/gs_queue.h"
#include "gs/gs_state.h"
#include "renderer/r_gs_gpu.h"
#include "renderer/r_native.h"
#include "shim.h"
#include "sys/sys_gpu.h"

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

using namespace dfs::renderer;
namespace sys = dfs::sys;

namespace {
// The size of the square the cases draw into, in pixels, and its width in 64 pixel pages.
constexpr int kSide = 128, kSidePages = 2;
// The PRIM bit that enables alpha blending.
constexpr uint64_t kPrimBlend = 1 << 6;
// ALPHA: the source over the destination by the source alpha, (Cs - Cd) * As + Cd.
constexpr uint64_t kAlphaOverDestination = 0 | 1ull << 2 | 0ull << 4 | 1ull << 6;
// How many native draws the unbounded case records.
constexpr int kManyDraws = 6000;
// How close a float must be to its expected value.
constexpr float kEpsilon = 1e-3f;

/** A device that keeps every list it replays with its vertices. */
class Recorder final : public sys::GpuDevice {
  public:
    std::vector<sys::GpuCommandList> lists;

    /** Keeps the list. */
    void replay(sys::GpuCommandList &list) override {
        lists.push_back(list);
    }
    /** Shows nothing. */
    void show(const sys::GpuDisplay &, sys::Rect, sys::Presentation,
              const sys::OverlayFrame *) override {}
    /** The largest side the recorder allows. */
    int max_size() const override {
        return 16384;
    }
    /** The recorder has no timer. */
    std::optional<uint64_t> last_gpu_ns() const override {
        return std::nullopt;
    }
};

/** One recorded draw with the vertices it indexes. */
struct Drawn {
    sys::GpuPipeline pipeline;
    std::vector<sys::GpuVertex> vertices;
};

Recorder g_device;

// Queues one register write without waiting for the raster thread.
void send_reg(int id, uint64_t value) {
    const uint64_t packet[] = {1ull << 60 | 0x8001, 0xE, value, static_cast<uint64_t>(id)};
    gif_write(reinterpret_cast<const uint8_t *>(packet), 2, 3);
}

// One recorded packet of the stream: a register write, or the id of a native draw.
struct Step {
    bool native;
    int reg;
    uint64_t value;
};

// Writes the packets of a stream in order.
void play(const std::vector<Step> &steps) {
    for (const Step &s : steps) {
        if (s.native) {
            uint64_t packet[4];
            gs_native_packet(s.value, packet);
            gif_write(reinterpret_cast<const uint8_t *>(packet), 2, 3);
        } else {
            send_reg(s.reg, s.value);
        }
    }
}

// Starts a case: a square frame at page zero, a scissor over all of it and an empty bridge.
void target(uint64_t fbmask = 0) {
    dfs::gs::drain();
    gs_gpu_reset();
    sys::gpu_service(g_device);
    g_device.lists.clear();
    std::memset(gs_reg, 0, sizeof gs_reg);
    send_reg(R_FRAME_1, uint64_t(kSidePages) << 16 | fbmask << 32);
    send_reg(R_ZBUF_1, 0x40 | 1ull << 32);
    send_reg(R_COLCLAMP, 1);
    send_reg(R_ALPHA_1, kAlphaOverDestination);
    send_reg(R_SCISSOR_1, uint64_t(kSide - 1) << 16 | uint64_t(kSide - 1) << 48);
    gs_pmode = 2;
    gs_smode2 = 0;
    gs_dispfb[1] = uint64_t(kSidePages) << 9;
    gs_display[1] = uint64_t(kSide - 1) << 32 | uint64_t(kSide - 1) << 44;
}

// Ends the field and lists every draw the device replayed, in order.
std::vector<Drawn> finish() {
    dfs::gs::push_present(1);
    dfs::gs::drain();
    sys::gpu_service(g_device);
    std::vector<Drawn> out;
    for (const auto &list : g_device.lists)
        for (const auto &command : list.commands) {
            if (command.kind != sys::GpuCommand::Kind::Pass)
                continue;
            for (const auto &draw : command.pass.draws) {
                const auto first = list.vertices.begin() + draw.first_vertex;
                out.push_back({draw.pipeline, {first, first + draw.vertex_count}});
            }
        }
    return out;
}

void guest_sprite(std::vector<Step> &steps, int x, int y, int w, int h, uint32_t rgba) {
    steps.push_back({false, R_PRIM, 6 | kPrimBlend});
    steps.push_back({false, R_RGBAQ, rgba | 0x80000000u});
    steps.push_back({false, R_XYZ2, uint64_t(x * 16) | uint64_t(y * 16) << 16});
    steps.push_back({false, R_XYZ2, uint64_t(x + w) * 16 | uint64_t(y + h) * 16 << 16});
}

MaterialHandle flat(Blend blend = Blend::Opaque) {
    MaterialDef def;
    def.blend = blend;
    return register_material(def);
}

uint64_t rect(MaterialHandle material, float x, float y, float w, float h, float r, float g,
              float b, float a = 1) {
    Quad q;
    q.x = x;
    q.y = y;
    q.width = w;
    q.height = h;
    q.color[0] = r;
    q.color[1] = g;
    q.color[2] = b;
    q.color[3] = a;
    return submit_quads({&q, 1}, material, kSide, kSide);
}

// The extent of the vertices of one draw.
struct Extent {
    float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
};

Extent extent_of(const Drawn &d) {
    Extent e;
    for (const auto &v : d.vertices) {
        e.x0 = std::fmin(e.x0, v.x);
        e.x1 = std::fmax(e.x1, v.x);
        e.y0 = std::fmin(e.y0, v.y);
        e.y1 = std::fmax(e.y1, v.y);
    }
    return e;
}

bool near(float a, float b) {
    return std::fabs(a - b) < kEpsilon;
}

void packet_shape() {
    uint64_t packet[4];
    gs_native_packet(0x123456789ull, packet);
    CHECK(packet[0] == (1ull << 60 | 0x8001) && packet[1] == 0xE);
    CHECK(packet[2] == 0x123456789ull && packet[3] == uint64_t(R_NATIVE_DRAW));
    CHECK(R_NATIVE_DRAW >= 0 && R_NATIVE_DRAW < 0x80);
}

// The guest draws are blended and the native one is opaque, so the blend flag tells them apart in
// the order the device got them.
void ordering() {
    registry_clear();
    const auto m = flat();
    const uint64_t blue = rect(m, 16, 16, 32, 32, 0, 0, 1);
    std::vector<Step> over, under;
    guest_sprite(over, 0, 0, 32, 32, 0x0000FF);
    over.push_back({true, 0, blue});
    guest_sprite(over, 24, 24, 8, 8, 0x00FF00);
    target();
    play(over);
    std::vector<Drawn> drawn = finish();
    CHECK(drawn.size() == 3);
    if (drawn.size() == 3) {
        CHECK(drawn[0].pipeline.blend.enabled && !drawn[1].pipeline.blend.enabled &&
              drawn[2].pipeline.blend.enabled);
        const Extent native = extent_of(drawn[1]);
        CHECK(near(native.x0, 16) && near(native.x1, 48) && near(native.y0, 16) &&
              near(native.y1, 48));
    }
    CHECK(gs_reg[R_NATIVE_DRAW] == blue);
    // The same draws with the native one first put it first.
    under.push_back({true, 0, blue});
    guest_sprite(under, 0, 0, 32, 32, 0x0000FF);
    target();
    play(under);
    drawn = finish();
    CHECK(drawn.size() == 2);
    if (drawn.size() == 2)
        CHECK(!drawn[0].pipeline.blend.enabled && drawn[1].pipeline.blend.enabled);
}

// A replayed stream draws its native draws again, and a released id draws nothing.
void replay() {
    registry_clear();
    const auto m = flat();
    const auto alpha = flat(Blend::Alpha);
    const uint64_t a = rect(m, 8, 8, 64, 64, 1, 0.5f, 0);
    const uint64_t b = rect(alpha, 40, 40, 64, 64, 1, 1, 1, 0.5f);
    std::vector<Step> steps;
    guest_sprite(steps, 0, 0, 100, 100, 0x404040);
    steps.push_back({true, 0, a});
    steps.push_back({true, 0, b});
    guest_sprite(steps, 50, 50, 10, 10, 0x123456);
    target();
    const uint64_t dispatched = gs_native_draws;
    play(steps);
    const std::vector<Drawn> first = finish();
    CHECK(first.size() == 4 && gs_native_draws == dispatched + 2);
    CHECK(gs_gpu_counters().native_draws == 2);
    target();
    const uint64_t again = gs_native_draws;
    play(steps);
    const std::vector<Drawn> second = finish();
    CHECK(gs_native_draws == again + 2 && gs_gpu_counters().native_draws == 2);
    CHECK(second.size() == first.size());
    // A released id reaches the bridge and draws nothing, so the two guest sprites stay.
    release_draws_before(next_draw_id());
    target();
    play(steps);
    const std::vector<Drawn> released = finish();
    CHECK(gs_gpu_counters().native_draws == 0 && released.size() == 2);
}

// A textured native draw samples its texture, the design space follows the scissor, the frame mask
// reaches the pipeline, and a texture handle the registry lost draws nothing.
void textured_and_clipped() {
    registry_clear();
    const std::vector<uint32_t> texels = {0xFF0000FFu, 0xFF00FF00u, 0xFFFF0000u, 0xFFFFFFFFu};
    const auto tex = register_texture(2, 2, texels);
    MaterialDef def;
    def.texture = tex;
    const auto m = register_material(def);
    Quad q;
    q.width = q.height = kSide;
    const uint64_t id = submit_quads({&q, 1}, m, kSide, kSide);
    target();
    play({{true, 0, id}});
    std::vector<Drawn> drawn = finish();
    CHECK(drawn.size() == 1);
    if (drawn.size() == 1) {
        CHECK(drawn[0].pipeline.textured && drawn[0].pipeline.sampler.texture != sys::kNoGpuName);
        const Extent whole = extent_of(drawn[0]);
        CHECK(near(whole.x0, 0) && near(whole.x1, kSide) && near(whole.y1, kSide));
    }
    // The design space follows the scissor.
    target();
    send_reg(R_SCISSOR_1, 63ull << 16 | 63ull << 48);
    play({{true, 0, id}});
    drawn = finish();
    CHECK(drawn.size() == 1);
    if (drawn.size() == 1) {
        const Extent part = extent_of(drawn[0]);
        CHECK(near(part.x0, 0) && near(part.x1, 64) && near(part.y0, 0) && near(part.y1, 64));
    }
    // The frame mask keeps the masked channels: blue is protected.
    target(0x00FF0000);
    play({{true, 0, id}});
    drawn = finish();
    CHECK(drawn.size() == 1);
    if (drawn.size() == 1) {
        const sys::GpuColorMask mask = drawn[0].pipeline.mask;
        CHECK(mask.r && mask.g && !mask.b);
    }
    // A material with a texture handle the registry lost is not drawn.
    registry_clear();
    target();
    play({{true, 0, id}});
    CHECK(finish().empty());
}

// The count of native draws has no fixed limit, and ids replay in any order.
void no_fixed_count() {
    registry_clear();
    const auto m = flat();
    std::vector<Step> steps;
    for (int i = 0; i < kManyDraws; ++i)
        steps.push_back({true, 0, rect(m, float(i % 100), float(i % 100), 4, 4, 1, 1, 1)});
    target();
    const uint64_t draws = gs_native_draws;
    play(steps);
    const std::vector<Drawn> drawn = finish();
    CHECK(gs_native_draws == draws + kManyDraws);
    CHECK(gs_gpu_counters().native_draws == uint64_t(kManyDraws));
    CHECK(drawn.size() == size_t(kManyDraws));
    std::vector<Step> reversed(steps.rbegin(), steps.rend());
    target();
    play(reversed);
    CHECK(finish().size() == size_t(kManyDraws));
}
} // namespace

int main() {
    test_begin();
    gs_init();
    packet_shape();
    ordering();
    replay();
    textured_and_clipped();
    no_fixed_count();
    return test_finish();
}
