// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "sys_overlay.h"
#include "sys_public.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace dfs::sys {

// The software fallback for the native overlay where no GPU device exists, such as headless tests.
// It rasterizes the same quads the GPU devices draw into a 0xAABBGGRR framebuffer. A GPU host never
// uses it.
struct SoftCanvas {
    uint32_t *pixels = nullptr;
    Size size{};

    void bind(uint32_t *buffer, Size s) {
        pixels = buffer;
        size = s;
    }

    static uint32_t blend_pixel(uint32_t dst, uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
        if (a == 0)
            return dst;
        if (a >= 255)
            return 0xff000000u | (b << 16) | (g << 8) | r;
        const uint32_t inv = 255 - a;
        const uint32_t dr = dst & 255u;
        const uint32_t dg = (dst >> 8) & 255u;
        const uint32_t db = (dst >> 16) & 255u;
        const uint32_t or_ = (r * a + dr * inv) / 255u;
        const uint32_t og = (g * a + dg * inv) / 255u;
        const uint32_t ob = (b * a + db * inv) / 255u;
        return 0xff000000u | (ob << 16) | (og << 8) | or_;
    }

    // Draws the frame with the design space placed over the whole bound buffer. Textured quads
    // sample nearest and are tinted by the vertex color. Returns the number of quads that reached a
    // pixel row.
    size_t draw_overlay(const OverlayFrame &frame) {
        if (!pixels || size.w <= 0 || size.h <= 0 || frame.design.w <= 0 || frame.design.h <= 0)
            return 0;
        const float sx = float(size.w) / float(frame.design.w),
                    sy = float(size.h) / float(frame.design.h);
        size_t drawn = 0;
        for (const auto &run : frame.runs) {
            const bool textured = run.key != 0;
            if (textured && (!run.texels || run.texture_size.w <= 0 || run.texture_size.h <= 0))
                continue;
            for (const auto &q : run.quads) {
                const float fx0 = q.x * sx, fy0 = q.y * sy, fx1 = (q.x + q.width) * sx,
                            fy1 = (q.y + q.height) * sy;
                if (!(fx1 > fx0) || !(fy1 > fy0))
                    continue;
                const int x0 = std::max(0, int(std::lround(fx0))),
                          y0 = std::max(0, int(std::lround(fy0)));
                const int x1 = std::min(size.w, int(std::lround(fx1))),
                          y1 = std::min(size.h, int(std::lround(fy1)));
                if (x0 >= x1 || y0 >= y1)
                    continue;
                ++drawn;
                const uint32_t tr = tint(q.color[0]), tg = tint(q.color[1]), tb = tint(q.color[2]),
                               ta = tint(q.color[3]);
                for (int y = y0; y < y1; ++y) {
                    uint32_t *out = pixels + size_t(y) * size.w;
                    int ty = 0;
                    if (textured) {
                        const float v =
                            q.v0 + (q.v1 - q.v0) * ((float(y) + 0.5f - fy0) / (fy1 - fy0));
                        ty = std::clamp(int(v * float(run.texture_size.h)), 0,
                                        run.texture_size.h - 1);
                    }
                    for (int x = x0; x < x1; ++x) {
                        uint32_t r = tr, g = tg, b = tb, a = ta;
                        if (textured) {
                            const float u =
                                q.u0 + (q.u1 - q.u0) * ((float(x) + 0.5f - fx0) / (fx1 - fx0));
                            const int tx = std::clamp(int(u * float(run.texture_size.w)), 0,
                                                      run.texture_size.w - 1);
                            const uint32_t px = run.texels[size_t(ty) * run.texture_size.w + tx];
                            r = (px & 255u) * tr / 255u;
                            g = ((px >> 8) & 255u) * tg / 255u;
                            b = ((px >> 16) & 255u) * tb / 255u;
                            a = (px >> 24) * ta / 255u;
                        }
                        out[x] = blend_pixel(out[x], r, g, b, a);
                    }
                }
            }
        }
        return drawn;
    }

    static uint32_t tint(float channel) {
        return uint32_t(std::clamp(channel, 0.f, 1.f) * 255.f + 0.5f);
    }

    static void apply_brightness(uint32_t *buffer, size_t count, int brightness) {
        if (!buffer || brightness >= 100)
            return;
        const uint32_t scale = uint32_t(std::clamp(brightness, 0, 100));
        for (size_t i = 0; i < count; ++i) {
            const uint32_t px = buffer[i];
            const uint32_t r = (px & 255u) * scale / 100u;
            const uint32_t g = ((px >> 8) & 255u) * scale / 100u;
            const uint32_t b = ((px >> 16) & 255u) * scale / 100u;
            buffer[i] = (px & 0xff000000u) | (b << 16) | (g << 8) | r;
        }
    }
};

} // namespace dfs::sys
