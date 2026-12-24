// SPDX-License-Identifier: GPL-3.0-or-later
// Pictures of GS draws: guest bytes go into the bridge, the software device draws them, and the
// guest reads back the bytes the PS2 arithmetic gives. Also shows of fields and of odd sizes.
#include "dfs_check.h"
#include "fakes/soft_gpu.h"
#include "renderer/r_gs_gpu.h"
#include "renderer/r_native.h"
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <tuple>

using namespace dfs;
using namespace dfs::renderer;

namespace {
/** One buffer page unit in pixels, the size of the buffer the cases draw into. */
constexpr int kWide = 64, kHigh = 32;
/** The largest difference of a channel, which leaves room for one rounding on each side. */
constexpr int kChannelBar = 1;
constexpr int kCs = 0, kCd = 1;

test::SoftGpu *g_soft = nullptr;
void serve() {
    (void)sys::gpu_service(g_soft->api());
}

/** An RGBA color in guest bytes. */
struct Bytes {
    int r, g, b, a = 128;
};

GsTarget buffer(uint32_t fbp = 0, int w = kWide, int h = kHigh, uint32_t fbw = 1) {
    GsTarget t{};
    t.zpsm = 0x30;
    t.fbp = fbp;
    t.fbw = fbw;
    t.zbp = 0x3000;
    t.sx1 = w - 1;
    t.sy1 = h - 1;
    return t;
}

/** A sprite of one color, depth and fog. */
GsDraw sprite(const GsTarget &t, sys::Rect at, Bytes c, uint32_t z = 0, float fog = 255) {
    GsDraw d{};
    d.kind = GsPrimitive::Sprite;
    d.vertex_count = 2;
    const float x1 = float(at.x + at.w), y1 = float(at.y + at.h);
    d.vertices[0] = {float(at.x), float(at.y), z, float(c.r), float(c.g), float(c.b),
                     float(c.a),  0,           0, 1,          fog,        false};
    d.vertices[1] = {x1,         y1, z, float(c.r), float(c.g), float(c.b),
                     float(c.a), 0,  0, 1,          fog,        false};
    d.target = t;
    d.state.colclamp = true;
    return d;
}

/** The color the guest reads at a pixel of a buffer. */
uint32_t pixel_at(int x, int y, uint32_t fbp = 0) {
    const auto pixels = gs_gpu_vram_needed(0, fbp, 1, {x, y, 1, 1});
    return pixels.empty() ? 0 : pixels[0];
}

/** Compares the rgb of a pixel with guest bytes. */
bool is(uint32_t pixel, Bytes c) {
    const int got[3] = {int(pixel & 255), int(pixel >> 8 & 255), int(pixel >> 16 & 255)};
    const int want[3] = {c.r, c.g, c.b};
    for (int i = 0; i < 3; ++i) {
        if (std::abs(got[i] - want[i]) > kChannelBar) {
            std::fprintf(stderr, "channel %d is %d and not %d\n", i, got[i], want[i]);
            return false;
        }
    }
    return true;
}

/** Starts a case on a buffer cleared to a color. */
void fresh(Bytes clear, int percent = 100) {
    gs_gpu_set_scale_percent(percent);
    registry_clear();
    gs_gpu_reset();
    gs_gpu_draw(sprite(buffer(), {0, 0, kWide, kHigh}, clear));
}

/** Covers the cases with every scale of the option. */
void colors(int percent) {
    const GsTarget t = buffer();
    const sys::Rect at{8, 8, 16, 16};
    fresh({10, 20, 30}, percent);
    CHECK(is(pixel_at(40, 20), {10, 20, 30}));
    gs_gpu_draw(sprite(t, at, {200, 128, 64}));
    CHECK(is(pixel_at(10, 10), {200, 128, 64}) && is(pixel_at(4, 4), {10, 20, 30}));
    // The source over the destination by the source alpha, where 128 is one.
    fresh({100, 100, 100}, percent);
    GsDraw blend = sprite(t, at, {200, 100, 0, 64});
    blend.state.abe = true;
    blend.state.ab_a = kCs, blend.state.ab_b = kCd, blend.state.ab_d = kCd;
    gs_gpu_draw(blend);
    CHECK(is(pixel_at(10, 10), {150, 100, 50}));
    // Fog takes the bytes of FOGCOL at 0 and keeps the fragment at 255.
    for (const float fog : {0.0f, 255.0f}) {
        fresh({0, 0, 0}, percent);
        GsDraw misty = sprite(t, at, {200, 100, 50}, 0, fog);
        misty.state.fge = true;
        misty.state.fogcol = 0xFF8040u;
        gs_gpu_draw(misty);
        CHECK(is(pixel_at(10, 10), fog == 0.0f ? Bytes{0x40, 0x80, 0xFF} : Bytes{200, 100, 50}));
    }
    // A nearer sprite has the larger Z and wins in either order.
    fresh({0, 0, 0}, percent);
    for (const auto &[z, x, color] : {std::tuple{0xC0000000u, 8, Bytes{255, 0, 0}},
                                      std::tuple{0x40000000u, 16, Bytes{0, 255, 0}}}) {
        GsDraw deep = sprite(t, {x, 8, 16, 16}, color, z);
        deep.state.zte = true;
        deep.state.ztst = 2;
        gs_gpu_draw(deep);
    }
    CHECK(is(pixel_at(20, 10), {255, 0, 0}) && is(pixel_at(28, 10), {0, 255, 0}));
    // The alpha test drops what lies under the reference.
    fresh({7, 7, 7}, percent);
    for (const int alpha : {0x30, 0x60}) {
        GsDraw tested = sprite(t, {alpha == 0x30 ? 0 : 32, 8, 16, 16}, {90, 90, 90, alpha});
        tested.state.ate = true;
        tested.state.atst = 5;
        tested.state.aref = 0x40;
        gs_gpu_draw(tested);
    }
    CHECK(is(pixel_at(4, 10), {7, 7, 7}) && is(pixel_at(36, 10), {90, 90, 90}));
}

/** A texel times the color, where 128 is one, and a target read as a texture. */
void textures() {
    const GsTarget t = buffer();
    fresh({0, 0, 0});
    const std::vector<uint32_t> texels = {0x80402010u, 0x80C86432u, 0x80402010u, 0x80C86432u};
    GsDraw textured = sprite(t, {8, 8, 16, 16}, {64, 64, 64});
    textured.texture.enabled = true;
    textured.texture.tcc = true;
    textured.texture.width = textured.texture.height = 2;
    for (auto &level : textured.texture.levels) {
        level = kNoTexture;
    }
    textured.texture.levels[0] = register_texture(2, 2, texels);
    textured.vertices[0].uv = textured.vertices[1].uv = true;
    textured.vertices[1].s = textured.vertices[1].t = 2;
    gs_gpu_draw(textured);
    CHECK(is(pixel_at(10, 10), {0x08, 0x10, 0x20}) && is(pixel_at(20, 10), {0x19, 0x32, 0x64}));
    // A buffer that was drawn first is the texture of the next draw.
    gs_gpu_draw(sprite(buffer(0x1000), {0, 0, kWide, kHigh}, {40, 80, 120}));
    GsDraw copied = textured;
    copied.vertices[0].r = copied.vertices[0].g = copied.vertices[0].b = 128;
    copied.vertices[1].r = copied.vertices[1].g = copied.vertices[1].b = 128;
    copied.texture.levels[0] = kNoTexture;
    copied.texture.tbp = 0x1000;
    copied.texture.tbw = 1;
    copied.texture.width = kWide;
    copied.texture.height = kHigh;
    gs_gpu_draw(copied);
    CHECK(is(pixel_at(10, 10), {40, 80, 120}) && gs_gpu_counters().target_copies == 1);
}

/** What the guest writes into a target it reads again, at every scale that keeps each pixel. */
void transfers() {
    std::vector<uint32_t> pixels;
    for (uint32_t i = 0; i < 64; ++i) {
        pixels.push_back(0xFF000000u | i * 3u << 16 | i * 2u << 8 | i);
    }
    for (const int percent : {100, 200}) {
        fresh({0, 0, 0}, percent);
        gs_gpu_vram_written(0, 0, 1, {4, 4, 8, 8}, pixels);
        CHECK(gs_gpu_vram_needed(0, 0, 1, {4, 4, 8, 8}) == pixels);
        CHECK(is(pixel_at(3, 4), {0, 0, 0}) && is(pixel_at(12, 4), {0, 0, 0}));
    }
    fresh({0, 0, 0}, 50);
    gs_gpu_vram_written(0, 0, 1, {4, 4, 8, 8}, std::vector<uint32_t>(64, 0xFF0000C8u));
    CHECK(is(pixel_at(5, 5), {200, 0, 0}) && is(pixel_at(14, 5), {0, 0, 0}));
    // A transfer past the end of a row is an alias and leaves the target alone.
    gs_gpu_vram_written(0, 0, 1, {60, 4, 8, 8}, std::vector<uint32_t>(64, 0xFF0000C8u));
    CHECK(gs_gpu_counters().unsupported_alias == 1);
}

/** Two fields of unequal height weave into one picture, and a display from before a change of the
 *  scale still shows. */
void fields() {
    const uint32_t even = 0, odd = 0x1000;
    fresh({200, 0, 0});
    gs_gpu_draw(sprite(buffer(odd, kWide, kHigh * 2), {0, 0, kWide, kHigh * 2}, {0, 0, 200}));
    sys::GpuDisplay first, second;
    CHECK(gs_gpu_present({even, 1, 0, 0, 0, kWide, kHigh, true, 0}, first));
    CHECK(gs_gpu_present({odd, 1, 0, 0, 0, kWide, kHigh, true, 1}, second));
    CHECK(second.other_field == first.target);
    const auto woven = g_soft->show(second, {kWide, kHigh});
    CHECK(is(woven[size_t(kWide) * 4], {200, 0, 0}) && is(woven[size_t(kWide) * 5], {0, 0, 200}));
    // The other field grows with this one, so a held display never names two sizes.
    gs_gpu_draw(sprite(buffer(odd, kWide, kHigh * 4), {8, kHigh * 3, 8, 8}, {9, 9, 9}));
    gs_gpu_set_scale_percent(50);
    GsDraw late = sprite(buffer(), {8, 8, 8, 8}, {9, 9, 9});
    gs_gpu_draw(late);
    sys::GpuDisplay after;
    CHECK(gs_gpu_present({even, 1, 0, 0, 0, kWide, kHigh, false, 0}, after));
    const auto held = g_soft->show(second, {kWide, kHigh});
    CHECK(is(held.back(), {0, 0, 200}) || is(held.back(), {200, 0, 0}));
    CHECK(after.source.w == kWide / 2);
}

/** The first and the last pixel of a display of any size land on the corners of an output of any
 *  size. */
void odd_sizes() {
    struct Shape {
        sys::Size display, output;
    };
    for (const Shape &s : {Shape{{1337, 777}, {1337, 777}}, Shape{{419, 1999}, {419, 1999}},
                           Shape{{1337, 777}, {20000, 10984}}}) {
        const uint32_t fbw = uint32_t(s.display.w + 63) / 64;
        const GsTarget t = buffer(0, s.display.w, s.display.h, fbw);
        gs_gpu_set_scale_percent(100);
        gs_gpu_reset();
        gs_gpu_draw(sprite(t, {0, 0, s.display.w, s.display.h}, {10, 20, 30}));
        gs_gpu_draw(sprite(t, {0, 0, 1, 1}, {200, 0, 0}));
        gs_gpu_draw(sprite(t, {s.display.w - 1, s.display.h - 1, 1, 1}, {0, 200, 0}));
        sys::GpuDisplay shown;
        CHECK(gs_gpu_present({0, fbw, 0, 0, 0, s.display.w, s.display.h, false, 0}, shown));
        const auto pixel = [&](int x, int y) {
            return g_soft->show(shown, s.output, sys::Rect{x, y, 1, 1})[0];
        };
        CHECK(is(pixel(0, 0), {200, 0, 0}) && is(pixel(s.output.w / 2, 0), {10, 20, 30}));
        CHECK(is(pixel(s.output.w - 1, s.output.h - 1), {0, 200, 0}));
    }
}
} // namespace

int main(int argc, char **argv) {
    test_begin();
    test::SoftGpu soft;
    g_soft = &soft;
    sys::set_gpu_enqueue_hook(serve);
    if (argc > 1 && std::string_view(argv[1]) == "heavy") {
        test_disarm(); // the large targets do not fit the budget of a unit test
        odd_sizes();
    } else {
        for (const int percent : {50, 100, 150, 200}) {
            colors(percent);
        }
        textures();
        transfers();
        fields();
    }
    gs_gpu_reset();
    sys::set_gpu_enqueue_hook(nullptr);
    return test_finish();
}
