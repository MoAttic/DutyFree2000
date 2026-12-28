// SPDX-License-Identifier: GPL-3.0-or-later
// Hor plus widescreen, the field of view override and the frustum widening of the current player.
#include "dfs_check.h"
extern "C" {
#include "g_math.h"
}
#include "g_public.h"
#include "ps2_runtime.h"
#include "sys/sys_public.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <utility>
#include <vector>

// The guest function table the promoted dispatch is built against. No guest code runs here.
constexpr uint32_t kTextBase = 0x200000, kTextEnd = 0x300000;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[(kTextEnd - kTextBase) / 4]{};
const uint32_t g_ps2RecompiledFunctionTableBase = kTextBase;
const uint32_t g_ps2RecompiledFunctionTableEnd = kTextEnd;

namespace {
constexpr float kPi = 3.14159265f;

bool near(float a, float b, float eps = 1e-5f) {
    return std::fabs(a - b) <= eps * (1.0f + std::fabs(b));
}

constexpr uint32_t kMatrixPerspective = 0x002B5258, kMatrix = 0x00700000;
/** The bytes of a player record that the cases clear, past every field they read. */
constexpr uint32_t kPlayerBytes = 0x1000;

/** Stands in for the guest matrixPerspective: the cot of half the field of view, over the aspect.
 */
void guest_perspective(uint8_t *ram, R5900Context *ctx, PS2Runtime *) {
    const float cot = 1.0f / std::tan(ctx->f[13] * 0.5f);
    float m[4][4] = {};
    m[0][0] = cot / ctx->f[12];
    m[1][1] = cot;
    std::memcpy(ram + getRegU32(ctx, 4), m, sizeof m);
    ctx->pc = getRegU32(ctx, 31);
}

/** Runs the promoted matrixPerspective on a guest memory, as the game calls it. */
void perspective(std::vector<uint8_t> &ram, float aspect, float fov_degrees) {
    static PS2Runtime runtime{shim_imports()};
    assert(game_register_native_promotions("us-2.0"));
    game_set_body_runner(guest_perspective);
    R5900Context ctx{};
    ctx.r[4] = _mm_cvtsi32_si128(static_cast<int>(kMatrix));
    ctx.f[12] = aspect;
    ctx.f[13] = fov_degrees * kPi / 180.0f;
    game_promote_lookup(kMatrixPerspective)(ram.data(), &ctx, &runtime);
}

/** The one guest memory of this test. A second one would not fit the CPU budget. */
std::vector<uint8_t> &guest_ram() {
    static std::vector<uint8_t> ram(PS2_RAM_SIZE);
    return ram;
}

// m[0][0] is cot(fov / 2) over the aspect, m[1][1] is cot(fov / 2).
void projection(float m[4][4], float aspect, float fov_degrees) {
    std::vector<uint8_t> &ram = guest_ram();
    perspective(ram, aspect, fov_degrees);
    std::memcpy(m, ram.data() + kMatrix, 16 * sizeof(float));
}

void widescreen_projection() {
    dfs_viewSet(1.0f, 0);
    float original[4][4];
    projection(original, 1.0f, 60.0f);
    assert(near(original[1][1], 1.0f / std::tan(30.0f * kPi / 180.0f)));
    assert(near(original[0][0], original[1][1]));

    // A 16 by 9 output shows 4/3 more to the sides at the same height.
    const float wide = dfs::sys::view_aspect_scale({1920, 1080}, true);
    assert(near(wide, 16.0f / 9.0f * 0.75f));
    dfs_viewSet(wide, 0);
    float m[4][4];
    projection(m, 1.0f, 60.0f);
    assert(near(m[1][1], original[1][1]));
    assert(near(m[0][0], original[0][0] / wide));
    // Ultrawide 21 by 9 and 32 by 9 scale the same way and stay in step with the output shape.
    for (auto [w, h] : std::vector<std::pair<int, int>>{{2560, 1080}, {3440, 1440}, {5120, 1440}}) {
        const float scale = dfs::sys::view_aspect_scale({w, h}, true);
        assert(near(scale, float(w) / float(h) * 0.75f, 1e-3f));
        dfs_viewSet(scale, 0);
        projection(m, 1.0f, 60.0f);
        assert(near(m[0][0] * (float(w) / float(h)), original[1][1] * 4.0f / 3.0f, 1e-3f));
    }
    // Widescreen off, and a narrow output, leave the original view.
    assert(dfs::sys::view_aspect_scale({1920, 1080}, false) == 1.0f);
    assert(dfs::sys::view_aspect_scale({-4, 0}, true) == 1.0f);
    // A bad scale never narrows the view or runs away.
    dfs_viewSet(0.2f, 0);
    assert(dfs_viewAspectScale() == 1.0f);
    dfs_viewSet(std::nanf(""), 0);
    assert(dfs_viewAspectScale() == 1.0f);
    dfs_viewSet(100.0f, 0);
    assert(dfs_viewAspectScale() == DFS_VIEW_MAX_SCALE);
    dfs_viewSet(1.0f, 0);
}

// Outputs of arbitrary shape follow the same arithmetic as the stock ones. The expected widening is
// the output aspect held between 16 by 9 and 32 by 9, over 4 by 3, with no table of sizes.
void odd_output_sizes() {
    float original[4][4], m[4][4];
    dfs_viewSet(1.0f, 0);
    projection(original, 1.0f, 60.0f);
    for (auto [w, h] : std::vector<std::pair<int, int>>{{20000, 10984}, {1337, 777}, {419, 1999}}) {
        const float shape = float(w) / float(h);
        const float held =
            shape < 16.0f / 9.0f ? 16.0f / 9.0f : (shape > 32.0f / 9.0f ? 32.0f / 9.0f : shape);
        const float scale = dfs::sys::view_aspect_scale({w, h}, true);
        assert(near(scale, held * 0.75f, 1e-2f));
        assert(dfs::sys::view_aspect_scale({w, h}, false) == 1.0f);
        dfs_viewSet(scale, 0);
        projection(m, 1.0f, 60.0f);
        assert(near(m[1][1], original[1][1]) && near(m[0][0] * scale, original[0][0]));
    }
    dfs_viewSet(1.0f, 0);
}

// The world is projected and culled exactly as wide as the picture is shown, on every shape from
// 4 by 3 through 48 by 9 and on tall phones, so no edge of the picture lacks world. Past 32 by 9
// the picture stops widening and the rest of the output is two equal bars.
void world_covers_the_picture() {
    float original[4][4], m[4][4];
    dfs_viewSet(1.0f, 0);
    projection(original, 1.0f, 60.0f);
    const float tan_x = 1.0f / original[0][0];
    for (auto [w, h] : std::vector<std::pair<int, int>>{{640, 480},
                                                        {1920, 1200},
                                                        {1920, 1080},
                                                        {2560, 1080},
                                                        {3440, 1440},
                                                        {3840, 1080},
                                                        {5760, 1080},
                                                        {1080, 2340},
                                                        {1170, 2532},
                                                        {1440, 3200},
                                                        {100000, 18750}}) {
        for (bool widescreen : {false, true}) {
            const dfs::sys::Rect dest = dfs::sys::fit_output({w, h}, widescreen);
            const float scale = dfs::sys::view_aspect_scale({w, h}, widescreen);
            dfs_viewSet(scale, 0);
            projection(m, 1.0f, 60.0f);
            // The edge the world is culled at projects onto the edge of the picture.
            float last[2] = {0, 0};
            assert(near(dfs_viewTanX(tan_x, last) * m[0][0], 1.0f));
            if (widescreen)
                assert(near(scale, float(dest.w) / float(dest.h) * 0.75f, 2e-3f));
            else
                assert(scale == 1.0f && (dest.w == w || dest.h == h) &&
                       std::abs(dest.w * 3 - dest.h * 4) <= 4);
        }
    }
    const dfs::sys::Rect triple = dfs::sys::fit_output({5760, 1080}, true);
    assert(triple.x == 960 && triple.y == 0 && triple.w == 3840 && triple.h == 1080);
    dfs_viewSet(1.0f, 0);
}

void fov_override() {
    float original[4][4], m[4][4];
    dfs_viewSet(1.0f, 0);
    projection(original, 1.0f, 60.0f);
    assert(near(dfs_viewFov(60.0f), 60.0f));
    // Zero keeps whatever the game asks for.
    projection(m, 1.0f, 75.0f);
    assert(near(m[1][1], 1.0f / std::tan(37.5f * kPi / 180.0f)));
    // A set field of view replaces the asked one in the projection and for the player.
    dfs_viewSet(1.0f, 90);
    assert(near(dfs_viewFov(60.0f), 90.0f));
    projection(m, 1.0f, 60.0f);
    assert(near(m[1][1], 1.0f) && near(m[0][0], 1.0f));
    // A zoomed view keeps its ratio to the normal 60: 30 degrees at fov 90 is 45, not a flat 90.
    projection(m, 1.0f, 30.0f);
    assert(near(m[1][1], 1.0f / std::tan(22.5f * kPi / 180.0f)));
    // The field of view and the widening work together: vertical from the fov, horizontal from
    // both.
    dfs_viewSet(4.0f / 3.0f, 90);
    projection(m, 1.0f, 60.0f);
    assert(near(m[1][1], 1.0f) && near(m[0][0], 0.75f));
    // Limits: a tiny or huge value is held in a safe range, and a negative one means original.
    dfs_viewSet(1.0f, 1);
    assert(near(dfs_viewFov(60.0f), float(DFS_VIEW_MIN_FOV)));
    dfs_viewSet(1.0f, 1000);
    assert(near(dfs_viewFov(60.0f), float(DFS_VIEW_MAX_FOV)));
    dfs_viewSet(1.0f, -5);
    assert(near(dfs_viewFov(60.0f), 60.0f));
    dfs_viewSet(1.0f, 0);
}

// Sniper scope and weapon zoom: the guest degrees times the set fov over 60, held in the safe
// bounds.
void zoom_fov() {
    dfs_viewSet(1.0f, 0);
    assert(dfs_viewFovOverride() == 0);
    // Zero leaves every guest value alone, a scope included.
    for (float guest : {5.0f, 20.0f, 60.0f, 100.0f})
        assert(dfs_viewFov(guest) == guest);
    dfs_viewSet(1.0f, 90);
    assert(dfs_viewFovOverride() == 90);
    assert(near(dfs_viewFov(60.0f), 90.0f));
    assert(near(dfs_viewFov(20.0f), 30.0f)); // scope
    assert(near(dfs_viewFov(40.0f), 60.0f)); // weapon zoom
    // The ratio to the normal view holds at every set fov.
    for (int fov : {45, 75, 110, 120}) {
        dfs_viewSet(1.0f, fov);
        for (float guest : {15.0f, 30.0f, 45.0f})
            assert(near(dfs_viewFov(guest) / dfs_viewFov(60.0f), guest / 60.0f, 1e-4f));
    }
    // A scope that would fall under the floor, or a zoom over the ceiling, is clamped.
    dfs_viewSet(1.0f, 30);
    assert(near(dfs_viewFov(10.0f), float(DFS_VIEW_MIN_FOV)));
    dfs_viewSet(1.0f, 150);
    assert(near(dfs_viewFov(100.0f), float(DFS_VIEW_MAX_FOV)));
    // A guest value that is zero or bad gives the set fov.
    dfs_viewSet(1.0f, 90);
    assert(near(dfs_viewFov(0.0f), 90.0f));
    assert(near(dfs_viewFov(std::nanf("")), 90.0f));
    // The projection follows: the scope at fov 90 is a 30 degree view, and the horizontal axis
    // keeps in step.
    float m[4][4];
    dfs_viewSet(4.0f / 3.0f, 90);
    projection(m, 1.0f, 20.0f);
    assert(near(m[1][1], 1.0f / std::tan(15.0f * kPi / 180.0f)));
    assert(near(m[0][0], m[1][1] * 0.75f));
    // tanY of the projected view and the widened tanX stay in the same ratio as with no override.
    const float tan_y = 1.0f / m[1][1];
    float last[2] = {0, 0};
    assert(near(dfs_viewTanX(tan_y, last), tan_y * 4.0f / 3.0f));
    dfs_viewSet(1.0f, 0);
}

void tan_x_widening() {
    float last[2] = {0, 0};
    dfs_viewSet(1.0f, 0);
    assert(dfs_viewTanX(0.8f, last) == 0.8f);
    dfs_viewSet(16.0f / 12.0f, 0);
    // The guest writes 0.8 again on the next tick, and the frustum widens by the scale.
    assert(near(dfs_viewTanX(0.8f, last), 0.8f * 16.0f / 12.0f));
    // A second multiply in the same tick sees the widened value and leaves it.
    const float once = 0.8f * 16.0f / 12.0f;
    assert(near(dfs_viewTanX(once, last), once));
    // The next tick writes the original again and widens it again, with no growth.
    for (int i = 0; i < 5; ++i)
        assert(near(dfs_viewTanX(0.8f, last), once));
    // A changed scale takes effect on the next guest write.
    dfs_viewSet(2.0f, 0);
    assert(near(dfs_viewTanX(0.8f, last), 1.6f));
    dfs_viewSet(1.0f, 0);
    assert(near(dfs_viewTanX(0.8f, last), 0.8f));
}

// The guest side, per version: the player record in guest memory, tanY from the fov and the
// horizontal tangent.
void guest_player() {
    for (const char *version : {"us-2.0", "us-1.1", "eu"}) {
        assert(game_promote_select(version));
        std::vector<uint8_t> &ram = guest_ram();
        const uint32_t player = 0x00800000, combined = 0x00900000,
                       pointer = game_view_player_pointer();
        assert(pointer && pointer < PS2_RAM_SIZE);
        std::memset(ram.data() + player, 0, kPlayerBytes);
        auto word = [&](uint32_t address) -> uint32_t & {
            return *reinterpret_cast<uint32_t *>(ram.data() + address);
        };
        auto real = [&](uint32_t address) -> float & {
            return *reinterpret_cast<float *>(ram.data() + address);
        };
        word(pointer) = player;
        word(player + 0x6e8) = combined;
        real(player + 0x100) = 0.6f;

        dfs_viewSet(1.0f, 0);
        game_view_after_multiply(ram.data(), combined);
        assert(real(player + 0x100) == 0.6f);

        // A multiply that is not the player's combined matrix changes nothing.
        dfs_viewSet(16.0f / 12.0f, 0);
        game_view_after_multiply(ram.data(), combined + 64);
        assert(real(player + 0x100) == 0.6f);
        game_view_after_multiply(ram.data(), combined);
        assert(near(real(player + 0x100), 0.6f * 16.0f / 12.0f));
        game_view_after_multiply(ram.data(), combined);
        assert(near(real(player + 0x100), 0.6f * 16.0f / 12.0f));

        // No player yet, or one outside RAM, is left alone.
        word(pointer) = 0;
        game_view_after_multiply(ram.data(), combined);
        word(pointer) = 0x7fffff00;
        game_view_after_multiply(ram.data(), combined);
        assert(near(real(player + 0x100), 0.6f * 16.0f / 12.0f));
    }
    dfs_viewSet(1.0f, 0);
}

/** The guest reads tanY from the player fov right after, so an override goes there too. */
void player_takes_the_override() {
    assert(game_promote_select("us-2.0"));
    std::vector<uint8_t> &ram = guest_ram();
    const uint32_t player = 0x00800000;
    std::memset(ram.data() + player, 0, kPlayerBytes);
    auto put = [&](uint32_t at, uint32_t value) { std::memcpy(ram.data() + at, &value, 4); };
    put(game_view_player_pointer(), player);
    put(player + 0x6e0, kMatrix);
    dfs_viewSet(1.0f, 90);
    perspective(ram, 1.0f, 60.0f);
    float fov = 0;
    std::memcpy(&fov, ram.data() + player + 0x104, sizeof fov);
    assert(near(fov, 90.0f));
    dfs_viewSet(1.0f, 0);
}
} // namespace

static int test_main() {
    widescreen_projection();
    odd_output_sizes();
    world_covers_the_picture();
    fov_override();
    zoom_fov();
    tan_x_widening();
    guest_player();
    player_takes_the_override();
    std::puts("view ok");
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
