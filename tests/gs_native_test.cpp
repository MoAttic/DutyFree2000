// SPDX-License-Identifier: GPL-3.0-or-later
// The GS packet id seam: native draws placed in the GIF stream by id draw in order with guest
// draws, replay cleanly and take no fixed count.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "gs/gs_queue.h"
#include "gs/gs_state.h"
#include "renderer/r_native.h"
#include "shim.h"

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
    dfs::gs::drain();
}

// One recorded packet of the stream: a register write, or the id of a native draw.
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
            dfs::gs::drain();
        } else {
            reg(s.reg, s.value);
        }
    }
}

static void target(int psm = PSMCT32) {
    std::memset(gs_reg, 0, sizeof gs_reg);
    std::memset(gs_vram, 0, 4 * 1024 * 1024);
    gs_vram_mark_all();
    reg(R_FRAME_1, 2ull << 16 | uint64_t(psm) << 24);
    reg(R_ZBUF_1, 0x40 | 1ull << 32);
    reg(R_COLCLAMP, 1);
    reg(R_SCISSOR_1, 127ull << 16 | 127ull << 48);
}

static void guest_sprite(std::vector<Step> &steps, int x, int y, int w, int h, uint32_t rgba) {
    steps.push_back({false, R_PRIM, 6});
    steps.push_back({false, R_RGBAQ, rgba | 0x80000000u});
    steps.push_back({false, R_XYZ2, uint64_t(x * 16) | uint64_t(y * 16) << 16});
    steps.push_back({false, R_XYZ2, uint64_t(x + w) * 16 | uint64_t(y + h) * 16 << 16});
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

static MaterialHandle flat(Blend blend = Blend::Opaque) {
    MaterialDef def;
    def.blend = blend;
    return register_material(def);
}

static uint64_t rect(MaterialHandle material, float x, float y, float w, float h, float r, float g,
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
    return submit_quads({&q, 1}, material, 128, 128);
}

static void packet_shape() {
    uint64_t packet[4];
    gs_native_packet(0x123456789ull, packet);
    CHECK(packet[0] == (1ull << 60 | 0x8001) && packet[1] == 0xE);
    CHECK(packet[2] == 0x123456789ull && packet[3] == uint64_t(R_NATIVE_DRAW));
    CHECK(R_NATIVE_DRAW >= 0 && R_NATIVE_DRAW < 0x80);
}

static void ordering() {
    registry_clear();
    const auto m = flat();
    const uint64_t blue = rect(m, 16, 16, 32, 32, 0, 0, 1);
    std::vector<Step> over, under;
    // Guest red, then native blue, then guest green: each draw sits where the stream put it.
    guest_sprite(over, 0, 0, 32, 32, 0x0000FF);
    over.push_back({true, 0, blue});
    guest_sprite(over, 24, 24, 8, 8, 0x00FF00);
    target();
    play(over);
    CHECK(pixel(4, 4) == 0x0000FF);   // guest only
    CHECK(pixel(20, 20) == 0xFF0000); // native over guest
    CHECK(pixel(28, 28) == 0x00FF00); // guest after native
    CHECK(pixel(40, 40) == 0xFF0000); // native only
    CHECK(pixel(60, 60) == 0);        // untouched
    // The same draws with the native one first put guest red on top of it.
    under.push_back({true, 0, blue});
    guest_sprite(under, 0, 0, 32, 32, 0x0000FF);
    target();
    play(under);
    CHECK(pixel(20, 20) == 0x0000FF);
    CHECK(pixel(40, 40) == 0xFF0000);
    CHECK(gs_reg[R_NATIVE_DRAW] == blue);
}

static void replay() {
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
    play(steps);
    const uint32_t first = frame_hash();
    CHECK(first != 0);
    target();
    CHECK(frame_hash() != first);
    const uint64_t draws = gs_native_draws;
    play(steps);
    CHECK(frame_hash() == first); // a replayed frame draws the native draws again
    CHECK(gs_native_draws == draws + 2);
    // Blending read what was under it: half white over the guest grey.
    CHECK(pixel(90, 90) == 0xA0A0A0 || pixel(90, 90) == 0x9F9F9F || pixel(90, 90) == 0xA1A1A1);
    // A released id draws nothing on replay and is counted as missed.
    release_draws_before(next_draw_id());
    target();
    const uint64_t missed = gs_native_missed;
    play(steps);
    CHECK(gs_native_missed == missed + 2 && pixel(20, 20) == 0x404040 && pixel(100, 100) == 0);
}

static void textured_and_clipped() {
    registry_clear();
    const std::vector<uint32_t> texels = {0xFF0000FFu, 0xFF00FF00u, 0xFFFF0000u, 0xFFFFFFFFu};
    const auto tex = register_texture(2, 2, texels);
    MaterialDef def;
    def.texture = tex;
    const auto m = register_material(def);
    Quad q;
    q.width = q.height = 128;
    const uint64_t id = submit_quads({&q, 1}, m, 128, 128);
    target();
    play({{true, 0, id}});
    CHECK(pixel(10, 10) == 0x0000FF && pixel(100, 10) == 0x00FF00);
    CHECK(pixel(10, 100) == 0xFF0000 && pixel(100, 100) == 0xFFFFFF);

    // The design space follows the scissor, and nothing draws outside it.
    target();
    reg(R_SCISSOR_1, 63ull << 16 | 63ull << 48);
    play({{true, 0, id}});
    CHECK(pixel(10, 10) == 0x0000FF && pixel(60, 60) == 0xFFFFFF);
    CHECK(pixel(80, 80) == 0 && pixel(80, 10) == 0);

    // The frame mask keeps the masked channels of what is under the draw.
    target();
    reg(R_FRAME_1, 2ull << 16 | uint64_t(0x00FF0000) << 32);
    play({{true, 0, id}});
    CHECK(pixel(10, 10) == 0x0000FF && pixel(100, 100) == 0x00FFFF);

    // A material with a texture handle the registry lost is not drawn.
    registry_clear();
    target();
    play({{true, 0, id}});
    CHECK(pixel(10, 10) == 0);
}

static void no_fixed_count() {
    registry_clear();
    const auto m = flat();
    std::vector<Step> steps;
    constexpr int kDraws = 6000;
    for (int i = 0; i < kDraws; ++i)
        steps.push_back({true, 0, rect(m, float(i % 100), float(i % 100), 4, 4, 1, 1, 1)});
    target();
    const uint64_t draws = gs_native_draws;
    play(steps);
    CHECK(gs_native_draws == draws + kDraws);
    CHECK(pixel(99, 99) == 0xFFFFFF);
    // Ids replay out of order too: the stream decides the order, not the registry.
    std::vector<Step> reversed(steps.rbegin(), steps.rend());
    target();
    play(reversed);
    CHECK(pixel(99, 99) == 0xFFFFFF);
}

int main() {
    gs_init();
    packet_shape();
    ordering();
    replay();
    textured_and_clipped();
    no_fixed_count();
    if (failures)
        return 1;
    std::printf("gs native ok\n");
    return 0;
}
