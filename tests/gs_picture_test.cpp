// SPDX-License-Identifier: GPL-3.0-or-later
// Pictures of GS draws: guest bytes go into the bridge, the software device draws them, and the
// guest reads back the bytes the PS2 arithmetic gives. Also shows of fields and of odd sizes.
#include "dfs_check.h"
#include "fakes/soft_gpu.h"
#include "renderer/r_gs_gpu.h"
#include "renderer/r_native.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <tuple>

using namespace dfs;
using namespace dfs::renderer;

namespace {
/** One buffer page unit in pixels, the size of the buffer the cases draw into. */
constexpr int kWide = 64, kHigh = 32;
/** The largest difference of a channel, which leaves room for one rounding on each side. */
constexpr int kChannelBar = 1;
constexpr int kCs = 0, kCd = 1, kZero = 2;
constexpr int kAs = 0, kFix = 2;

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
void fresh(Bytes clear, sys::Scale scale = {}) {
    gs_gpu_set_scale(scale);
    registry_clear();
    gs_gpu_reset();
    gs_gpu_draw(sprite(buffer(), {0, 0, kWide, kHigh}, clear));
}

/** Covers the cases at a scale. */
void colors(sys::Scale scale) {
    const GsTarget t = buffer();
    const sys::Rect at{8, 8, 16, 16};
    fresh({10, 20, 30}, scale);
    CHECK(is(pixel_at(40, 20), {10, 20, 30}));
    gs_gpu_draw(sprite(t, at, {200, 128, 64}));
    CHECK(is(pixel_at(10, 10), {200, 128, 64}) && is(pixel_at(4, 4), {10, 20, 30}));
    // The source over the destination by the source alpha, where 128 is one.
    fresh({100, 100, 100}, scale);
    GsDraw blend = sprite(t, at, {200, 100, 0, 64});
    blend.state.abe = true;
    blend.state.ab_a = kCs, blend.state.ab_b = kCd, blend.state.ab_d = kCd;
    gs_gpu_draw(blend);
    CHECK(is(pixel_at(10, 10), {150, 100, 50}));
    // Fog takes the bytes of FOGCOL at 0 and keeps the fragment at 255.
    for (const float fog : {0.0f, 255.0f}) {
        fresh({0, 0, 0}, scale);
        GsDraw misty = sprite(t, at, {200, 100, 50}, 0, fog);
        misty.state.fge = true;
        misty.state.fogcol = 0xFF8040u;
        gs_gpu_draw(misty);
        CHECK(is(pixel_at(10, 10), fog == 0.0f ? Bytes{0x40, 0x80, 0xFF} : Bytes{200, 100, 50}));
    }
    // A nearer sprite has the larger Z and wins in either order.
    fresh({0, 0, 0}, scale);
    for (const auto &[z, x, color] : {std::tuple{0xC0000000u, 8, Bytes{255, 0, 0}},
                                      std::tuple{0x40000000u, 16, Bytes{0, 255, 0}}}) {
        GsDraw deep = sprite(t, {x, 8, 16, 16}, color, z);
        deep.state.zte = true;
        deep.state.ztst = 2;
        gs_gpu_draw(deep);
    }
    CHECK(is(pixel_at(20, 10), {255, 0, 0}) && is(pixel_at(28, 10), {0, 255, 0}));
    // The alpha test drops what lies under the reference.
    fresh({7, 7, 7}, scale);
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

/** One GS channel after ((source * alpha) >> 7) + under, held to a byte, as the PS2 computes it. */
int weighed(int source, int alpha, int under = 0) {
    return std::min((source * alpha >> 7) + under, 255);
}

/** The game draws its rooms with the color times its alpha, and counts the alpha to 255 with 128 as
 *  one. Every alpha gives what the arithmetic of the PS2 gives. */
void bright_alpha(sys::Scale scale) {
    const GsTarget t = buffer();
    const auto weigh = [](GsDraw d, int c, int under, int fix = 0) {
        d.state.abe = d.state.zte = true;
        d.state.ztst = 2;
        d.state.ab_a = kCs, d.state.ab_b = kZero, d.state.ab_c = c, d.state.ab_d = under;
        d.state.fix = fix;
        return d;
    };
    for (const int alpha : {0, 64, 128, 129, 192, 255}) {
        fresh({50, 60, 70}, scale);
        gs_gpu_draw(weigh(sprite(t, {0, 8, 8, 16}, {40, 100, 200, alpha}), kAs, kZero));
        gs_gpu_draw(weigh(sprite(t, {16, 8, 8, 16}, {40, 100, 200, alpha}), kAs, kCd));
        gs_gpu_draw(weigh(sprite(t, {32, 8, 8, 16}, {40, 100, 200}), kFix, kZero, alpha));
        const Bytes alone{weighed(40, alpha), weighed(100, alpha), weighed(200, alpha)};
        const Bytes added{weighed(40, alpha, 50), weighed(100, alpha, 60), weighed(200, alpha, 70)};
        CHECK(is(pixel_at(4, 12), alone) && is(pixel_at(36, 12), alone));
        CHECK(is(pixel_at(20, 12), added));
    }
    // Two bright sprites over each other: the nearer one wins in either order and is not added to.
    for (const bool near_first : {false, true}) {
        fresh({0, 0, 0}, scale);
        const GsDraw far = weigh(sprite(t, {8, 8, 16, 16}, {100, 0, 0, 192}, 1u << 20), kAs, kZero);
        const GsDraw near =
            weigh(sprite(t, {16, 8, 16, 16}, {0, 100, 0, 192}, 1u << 30), kAs, kZero);
        gs_gpu_draw(near_first ? near : far);
        gs_gpu_draw(near_first ? far : near);
        CHECK(is(pixel_at(12, 12), {150, 0, 0}) && is(pixel_at(20, 12), {0, 150, 0}));
        CHECK(is(pixel_at(28, 12), {0, 150, 0}));
    }
}

/** A shaded triangle whose alpha rises past one keeps getting brighter, with no step at one. A
 *  texture weighs the same way. */
void bright_ramp() {
    fresh({0, 0, 0});
    GsDraw ramp = sprite(buffer(), {0, 0, kWide, kHigh}, {100, 100, 100});
    ramp.kind = GsPrimitive::Triangle;
    ramp.vertex_count = 3;
    ramp.gouraud = true;
    ramp.vertices[1] = ramp.vertices[2] = ramp.vertices[0];
    ramp.vertices[1].x = 2.0f * kWide;
    ramp.vertices[2].y = 2.0f * kHigh;
    ramp.vertices[0].a = ramp.vertices[2].a = 0;
    ramp.vertices[1].a = 508; // 254 at the right end of the buffer
    ramp.state.abe = true;
    ramp.state.ab_b = kZero, ramp.state.ab_d = kZero;
    gs_gpu_draw(ramp);
    for (const int x : {4, 20, 31, 32, 33, 40, 60}) {
        const float alpha = (float(x) + 0.5f) * 508.0f / (2.0f * kWide);
        const int level = int(std::lround(100.0f * alpha / 128.0f));
        CHECK(is(pixel_at(x, 1), {level, level, level}));
    }
    const std::vector<uint32_t> texels(4, 0x80646464u);
    fresh({0, 0, 0});
    GsDraw lit = sprite(buffer(), {8, 8, 16, 16}, {128, 128, 128, 192});
    lit.state = ramp.state;
    lit.texture.enabled = lit.texture.tcc = true;
    lit.texture.width = lit.texture.height = 2;
    std::fill(std::begin(lit.texture.levels), std::end(lit.texture.levels), kNoTexture);
    lit.texture.levels[0] = register_texture(2, 2, texels);
    gs_gpu_draw(lit);
    CHECK(is(pixel_at(10, 10), {150, 150, 150}) && gs_gpu_counters().bright == 1);
}

/** What the guest writes into a target it reads again, at every scale that keeps each pixel and at
 *  every place, whatever the rounding of the scale does there. */
void transfers(sys::Scale scale) {
    std::vector<uint32_t> pixels;
    for (uint32_t i = 0; i < 64; ++i) {
        pixels.push_back(0xFF000000u | i * 3u << 16 | i * 2u << 8 | i);
    }
    for (const sys::Rect at : {sys::Rect{4, 4, 8, 8},
                               {0, 0, 8, 8},
                               {13, 7, 8, 8},
                               {55, 23, 8, 8},
                               {31, 1, 4, 16},
                               {3, 5, 32, 2}}) {
        fresh({0, 0, 0}, scale);
        gs_gpu_vram_written(0, 0, 1, at, pixels);
        CHECK(gs_gpu_vram_needed(0, 0, 1, at) == pixels);
        CHECK(is(pixel_at(at.x + at.w, at.y), {0, 0, 0}));
        CHECK(at.x == 0 || is(pixel_at(at.x - 1, at.y), {0, 0, 0}));
        CHECK(at.y == 0 || is(pixel_at(at.x, at.y - 1), {0, 0, 0}));
        CHECK(pixel_at(at.x + at.w - 1, at.y + at.h - 1) == pixels.back());
    }
}

/** A picture the guest draws once stays whole through a change of the scale and back. */
void a_resize_keeps_the_picture(std::initializer_list<sys::Scale> scales) {
    fresh({10, 20, 30});
    gs_gpu_draw(sprite(buffer(), {40, 8, 16, 16}, {200, 100, 50}));
    for (const sys::Scale scale : scales) {
        gs_gpu_set_scale(scale);
        sys::GpuDisplay shown;
        CHECK(gs_gpu_present({0, 1, 0, 0, 0, kWide, kHigh, false, 0}, shown));
        CHECK(shown.source.h == scale.edge(kHigh));
        CHECK(is(pixel_at(48, 16), {200, 100, 50}) && is(pixel_at(20, 16), {10, 20, 30}));
        CHECK(is(pixel_at(60, 28), {10, 20, 30}) && is(pixel_at(2, 2), {10, 20, 30}));
    }
}

/** A scale under one cannot keep each pixel, but every read stays inside what was written. */
void small_transfers() {
    fresh({0, 0, 0}, {1, 2});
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
    gs_gpu_set_scale({1, 2});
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
        gs_gpu_set_scale({});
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

/** A field of the game at the height of an odd window: one target row for each window row, two
 *  scissors that meet in a clean line, and the corners in their places. */
void window_heights() {
    constexpr int kFieldWide = 640, kFieldRows = 224, kSplit = 101;
    for (const sys::Size window : {sys::Size{1337, 777}, {419, 1999}}) {
        const sys::Scale scale{window.h, kFieldRows};
        gs_gpu_set_scale(scale);
        gs_gpu_reset();
        const GsTarget whole = buffer(0, kFieldWide, kFieldRows, 10);
        gs_gpu_draw(sprite(whole, {0, 0, kFieldWide, kFieldRows}, {0, 0, 0}));
        // Both halves add to the picture, so a row in both would be brighter and one in none dark.
        for (const bool lower : {false, true}) {
            GsTarget part = whole;
            part.sy0 = lower ? kSplit : 0;
            part.sy1 = lower ? kFieldRows - 1 : kSplit - 1;
            GsDraw add = sprite(part, {0, 0, kFieldWide, kFieldRows},
                                lower ? Bytes{0, 90, 0} : Bytes{90, 0, 0});
            add.state.abe = true;
            add.state.ab_b = kZero, add.state.ab_d = kCd;
            gs_gpu_draw(add);
        }
        sys::GpuDisplay shown;
        CHECK(gs_gpu_present({0, 10, 0, 0, 0, kFieldWide, kFieldRows, false, 0}, shown));
        CHECK(shown.source.h == window.h);
        const auto column = g_soft->show(shown, window, sys::Rect{7, 0, 1, window.h});
        for (int y = 0; y < window.h; ++y) {
            const bool lower = y >= scale.edge(kSplit);
            CHECK(is(column[size_t(y)], lower ? Bytes{0, 90, 0} : Bytes{90, 0, 0}));
        }
        const auto back = gs_gpu_vram_needed(0, 0, 10, {639, 0, 1, kFieldRows});
        CHECK(back.size() == size_t(kFieldRows));
        for (size_t y = 0; y < back.size(); ++y) {
            CHECK(is(back[y], y >= size_t(kSplit) ? Bytes{0, 90, 0} : Bytes{90, 0, 0}));
        }
    }
}
/** Overlapping sprites that blend and write depth. With a read after each, every draw goes to the
 *  device alone. Without, the draws of the run adjoin and share GL calls. */
std::vector<uint32_t> overlapping(bool alone, sys::Scale scale, uint64_t &calls,
                                  sys::GpuDisplay &shown) {
    fresh({20, 40, 60}, scale);
    const uint64_t before = sys::gpu_counters().draw_calls;
    for (int i = 0; i < 6; ++i) {
        GsDraw d = sprite(buffer(), {4 + i * 5, 2 + i * 3, 20, 14}, {40 * i, 200 - 30 * i, 90, 80},
                          uint32_t(1 + i % 3) << 28);
        d.state.abe = true;
        d.state.ab_a = kCs, d.state.ab_b = kCd, d.state.ab_d = kCd;
        d.state.zte = true;
        d.state.ztst = 2;
        d.state.fogcol = uint32_t(i) * 0x101010u; // fog is off, so it changes nothing
        gs_gpu_draw(d);
        if (alone) {
            (void)gs_gpu_vram_needed(0, 0, 1, {0, 0, 1, 1});
        }
    }
    const auto pixels = gs_gpu_vram_needed(0, 0, 1, {0, 0, kWide, kHigh});
    calls = sys::gpu_counters().draw_calls - before;
    CHECK(gs_gpu_present({0, 1, 0, 0, 0, kWide, kHigh, false, 0}, shown));
    return pixels;
}

/** Joined and unjoined draws give the same pixels, in the buffer and in outputs no display has. */
void joined_pictures() {
    for (const sys::Scale scale : {sys::Scale{1, 1}, {3, 2}}) {
        uint64_t apart = 0, together = 0;
        sys::GpuDisplay shown;
        const auto unjoined = overlapping(true, scale, apart, shown);
        std::vector<std::vector<uint32_t>> outputs;
        const sys::Size sizes[] = {{20000, 10984}, {1337, 777}, {419, 1999}};
        for (const sys::Size out : sizes) {
            outputs.push_back(g_soft->show(shown, out, {out.w / 3, out.h / 3, 32, 32}));
        }
        const auto joined = overlapping(false, scale, together, shown);
        CHECK(joined.size() == size_t(kWide * kHigh) && joined == unjoined);
        for (size_t i = 0; i < std::size(sizes); ++i) {
            const sys::Size out = sizes[i];
            CHECK(outputs[i] == g_soft->show(shown, out, {out.w / 3, out.h / 3, 32, 32}));
        }
        // The clear of fresh() is a clear of the pass and no draw call.
        CHECK(apart == 6 && together == 1);
    }
}
/** A small pseudo random stream, the same on every run. */
struct Dice {
    uint32_t at = 2463534242u;
    int roll(int sides) {
        at ^= at << 13, at ^= at >> 17, at ^= at << 5;
        return int(at % uint32_t(sides));
    }
};

/** Sprites and triangles of many states, some over one another and many apart: blends, depth tests,
 *  alpha tests with fail passes and bright draws. */
std::vector<GsDraw> scattered() {
    Dice dice;
    std::vector<GsDraw> out;
    for (int i = 0; i < 160; ++i) {
        const sys::Rect at{dice.roll(kWide - 8), dice.roll(kHigh - 6), 1 + dice.roll(8),
                           1 + dice.roll(6)};
        const Bytes color{dice.roll(256), dice.roll(256), dice.roll(256), 40 + dice.roll(216)};
        GsDraw d = sprite(buffer(), at, color, uint32_t(1 + dice.roll(3)) << 28);
        if (dice.roll(3) == 0) {
            d.kind = GsPrimitive::Triangle;
            d.vertex_count = 3;
            d.vertices[2] = d.vertices[0];
            d.vertices[2].y = d.vertices[1].y;
        }
        const int kind = dice.roll(5);
        d.state.abe = kind == 1 || kind == 2;
        d.state.ab_a = kCs, d.state.ab_b = kind == 2 ? kZero : kCd, d.state.ab_d = kCd;
        d.state.zte = dice.roll(2) == 0;
        d.state.ztst = 1 + dice.roll(3);
        d.state.ate = kind == 3;
        d.state.atst = 5;
        d.state.aref = 0x60;
        d.state.afail = 1 + dice.roll(3);
        d.target.zmsk = dice.roll(3) == 0;
        out.push_back(d);
    }
    return out;
}

/** Draws the scattered scene, each draw alone on the device or all in one pass. */
std::vector<uint32_t> scatter(bool alone, sys::Scale scale, uint64_t &calls,
                              sys::GpuDisplay &shown) {
    fresh({20, 40, 60}, scale);
    const uint64_t before = sys::gpu_counters().draw_calls;
    for (const GsDraw &d : scattered()) {
        gs_gpu_draw(d);
        if (alone) {
            (void)gs_gpu_vram_needed(0, 0, 1, {0, 0, 1, 1});
        }
    }
    const auto pixels = gs_gpu_vram_needed(0, 0, 1, {0, 0, kWide, kHigh});
    calls = sys::gpu_counters().draw_calls - before;
    CHECK(gs_gpu_present({0, 1, 0, 0, 0, kWide, kHigh, false, 0}, shown));
    return pixels;
}

/** Draws that are ordered by pipeline give the pixels of draws sent one by one. */
void ordered_pictures() {
    for (const sys::Scale scale : {sys::Scale{1, 1}, {3, 2}, {777, 448}, {1999, 224}}) {
        uint64_t apart = 0, together = 0;
        sys::GpuDisplay shown;
        const auto one_by_one = scatter(true, scale, apart, shown);
        const sys::Size sizes[] = {{1337, 777}, {419, 1999}};
        std::vector<std::vector<uint32_t>> outputs;
        for (const sys::Size out : sizes) {
            outputs.push_back(g_soft->show(shown, out));
        }
        const auto ordered = scatter(false, scale, together, shown);
        CHECK(ordered.size() == size_t(kWide * kHigh) && ordered == one_by_one);
        for (size_t i = 0; i < std::size(sizes); ++i) {
            CHECK(outputs[i] == g_soft->show(shown, sizes[i]));
        }
        CHECK(together < apart);
        std::printf("scattered draws at %d/%d: draw calls %llu -> %llu\n", scale.num, scale.den,
                    static_cast<unsigned long long>(apart),
                    static_cast<unsigned long long>(together));
    }
}
} // namespace

int main(int argc, char **argv) {
    test_begin();
    test::SoftGpu soft;
    g_soft = &soft;
    sys::set_gpu_enqueue_hook(serve);
    CaseGroup cases(argc, argv);
    cases.run("colors", [] {
        for (const sys::Scale scale : {sys::Scale{1, 2}, {1, 1}, {3, 2}}) {
            colors(scale);
        }
    });
    cases.run("bright_alpha", [] { bright_alpha({}); });
    cases.run("bright_ramp", bright_ramp);
    cases.run("textures", textures);
    cases.run("transfers", [] {
        for (const sys::Scale scale : {sys::Scale{1, 1}, {21, 20}, {3, 2}, {2, 1}}) {
            transfers(scale);
        }
    });
    cases.run("small_transfers", small_transfers);
    cases.run("a_resize_keeps_the_picture", [] { a_resize_keeps_the_picture({{3, 2}, {1, 1}}); });
    cases.run("fields", fields);
    // The large targets and the many draws do not fit the budget of a unit test.
    cases.run_heavy("odd_window_scale", [] {
        colors({777, 448});
        transfers({777, 448});
        a_resize_keeps_the_picture({{777, 224}, {3, 2}, {1999, 224}, {1, 1}});
    });
    cases.run_heavy("joined_pictures", joined_pictures);
    cases.run_heavy("odd_sizes", odd_sizes);
    cases.run_heavy("window_heights", window_heights);
    cases.run_heavy("ordered_pictures", ordered_pictures);
    // The scales of the three odd windows over a frame of 448 rows and a field of 224.
    cases.run_heavy("window_scales", [] {
        for (const int height : {777, 1999, 10984}) {
            for (const int rows : {448, 224}) {
                colors({height, rows});
                bright_alpha({height, rows});
                transfers({height, rows});
            }
        }
    });
    gs_gpu_reset();
    sys::set_gpu_enqueue_hook(nullptr);
    return test_finish();
}
