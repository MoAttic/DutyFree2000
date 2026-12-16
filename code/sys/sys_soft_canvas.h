// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "sys_public.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace dfs::sys {

// Software 2D overlay canvas over 0xAABBGGRR framebuffers for non-SDL platforms.
struct SoftCanvas {
    uint32_t *pixels = nullptr;
    Size size{};
    bool has_clip = false;
    Rect clip_rect{};
    std::vector<uint32_t> atlas;
    Size atlas_size{};
    std::vector<uint32_t> font_atlas;
    Size font_size{};

    void bind(uint32_t *buffer, Size s) {
        pixels = buffer;
        size = s;
        has_clip = false;
    }

    void clip(const Rect *rect) {
        if (!rect) {
            has_clip = false;
            return;
        }
        has_clip = true;
        clip_rect = *rect;
    }

    static uint32_t blend_pixel(uint32_t dst, uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
        if (a == 0) return dst;
        if (a >= 255) return 0xff000000u | (b << 16) | (g << 8) | r;
        const uint32_t inv = 255 - a;
        const uint32_t dr = dst & 255u;
        const uint32_t dg = (dst >> 8) & 255u;
        const uint32_t db = (dst >> 16) & 255u;
        const uint32_t or_ = (r * a + dr * inv) / 255u;
        const uint32_t og = (g * a + dg * inv) / 255u;
        const uint32_t ob = (b * a + db * inv) / 255u;
        return 0xff000000u | (ob << 16) | (og << 8) | or_;
    }

    void fill(Rect rect, uint32_t rrggbbaa) {
        if (!pixels || size.w <= 0 || size.h <= 0 || rect.w <= 0 || rect.h <= 0) return;
        int x0 = std::max(0, rect.x);
        int y0 = std::max(0, rect.y);
        int x1 = std::min(size.w, rect.x + rect.w);
        int y1 = std::min(size.h, rect.y + rect.h);
        if (has_clip) {
            x0 = std::max(x0, clip_rect.x);
            y0 = std::max(y0, clip_rect.y);
            x1 = std::min(x1, clip_rect.x + clip_rect.w);
            y1 = std::min(y1, clip_rect.y + clip_rect.h);
        }
        if (x0 >= x1 || y0 >= y1) return;
        const uint32_t r = rrggbbaa >> 24;
        const uint32_t g = (rrggbbaa >> 16) & 255u;
        const uint32_t b = (rrggbbaa >> 8) & 255u;
        const uint32_t a = rrggbbaa & 255u;
        if (a == 0) return;
        if (a == 255) {
            const uint32_t solid = 0xff000000u | (b << 16) | (g << 8) | r;
            for (int y = y0; y < y1; ++y)
                std::fill(pixels + y * size.w + x0, pixels + y * size.w + x1, solid);
            return;
        }
        for (int y = y0; y < y1; ++y) {
            uint32_t *row = pixels + y * size.w;
            for (int x = x0; x < x1; ++x) row[x] = blend_pixel(row[x], r, g, b, a);
        }
    }

    bool atlas_ready() const { return !atlas.empty(); }

    bool upload_atlas(const void *rgba32, Size s) {
        if (!rgba32 || s.w <= 0 || s.h <= 0) return false;
        atlas_size = s;
        atlas.resize(size_t(s.w) * s.h);
        std::memcpy(atlas.data(), rgba32, atlas.size() * sizeof(uint32_t));
        return true;
    }

    void draw_icon(Rect src, Rect dst) {
        if (!pixels || atlas.empty() || size.w <= 0 || size.h <= 0 ||
            src.w <= 0 || src.h <= 0 || dst.w <= 0 || dst.h <= 0)
            return;
        int x0 = std::max(0, dst.x);
        int y0 = std::max(0, dst.y);
        int x1 = std::min(size.w, dst.x + dst.w);
        int y1 = std::min(size.h, dst.y + dst.h);
        if (has_clip) {
            x0 = std::max(x0, clip_rect.x);
            y0 = std::max(y0, clip_rect.y);
            x1 = std::min(x1, clip_rect.x + clip_rect.w);
            y1 = std::min(y1, clip_rect.y + clip_rect.h);
        }
        if (x0 >= x1 || y0 >= y1) return;
        for (int y = y0; y < y1; ++y) {
            const int sy = std::clamp(src.y + (y - dst.y) * src.h / dst.h, 0, atlas_size.h - 1);
            uint32_t *out = pixels + y * size.w;
            const uint32_t *in = atlas.data() + sy * atlas_size.w;
            for (int x = x0; x < x1; ++x) {
                const int sx = std::clamp(src.x + (x - dst.x) * src.w / dst.w, 0, atlas_size.w - 1);
                const uint32_t px = in[sx];
                out[x] = blend_pixel(out[x], px & 255u, (px >> 8) & 255u, (px >> 16) & 255u, px >> 24);
            }
        }
    }

    bool font_ready() const { return !font_atlas.empty(); }

    bool upload_font(const void *rgba32, Size s) {
        if (!rgba32 || s.w <= 0 || s.h <= 0) return false;
        font_size = s;
        font_atlas.resize(size_t(s.w) * size_t(s.h));
        std::memcpy(font_atlas.data(), rgba32, font_atlas.size() * sizeof(uint32_t));
        return true;
    }

    void draw_glyph(Rect src, Rect dst, uint32_t rrggbbaa) {
        if (!pixels || font_atlas.empty() || size.w <= 0 || size.h <= 0 ||
            src.w <= 0 || src.h <= 0 || dst.w <= 0 || dst.h <= 0)
            return;
        const uint32_t ta = rrggbbaa & 255u;
        if (ta == 0) return;
        int x0 = std::max(0, dst.x);
        int y0 = std::max(0, dst.y);
        int x1 = std::min(size.w, dst.x + dst.w);
        int y1 = std::min(size.h, dst.y + dst.h);
        if (has_clip) {
            x0 = std::max(x0, clip_rect.x);
            y0 = std::max(y0, clip_rect.y);
            x1 = std::min(x1, clip_rect.x + clip_rect.w);
            y1 = std::min(y1, clip_rect.y + clip_rect.h);
        }
        if (x0 >= x1 || y0 >= y1) return;
        const uint32_t tr = rrggbbaa >> 24;
        const uint32_t tg = (rrggbbaa >> 16) & 255u;
        const uint32_t tb = (rrggbbaa >> 8) & 255u;
        for (int y = y0; y < y1; ++y) {
            const int sy = std::clamp(src.y + (y - dst.y) * src.h / dst.h, 0, font_size.h - 1);
            uint32_t *out = pixels + y * size.w;
            const uint32_t *in = font_atlas.data() + sy * font_size.w;
            for (int x = x0; x < x1; ++x) {
                const int sx = std::clamp(src.x + (x - dst.x) * src.w / dst.w, 0, font_size.w - 1);
                const uint32_t px = in[sx];
                const uint32_t a = ((px >> 24) * ta) / 255u;
                if (a == 0) continue;
                const uint32_t r = ((px & 255u) * tr) / 255u;
                const uint32_t g = (((px >> 8) & 255u) * tg) / 255u;
                const uint32_t b = (((px >> 16) & 255u) * tb) / 255u;
                out[x] = blend_pixel(out[x], r, g, b, a);
            }
        }
    }

    static void apply_brightness(uint32_t *buffer, size_t count, int brightness) {
        if (!buffer || brightness >= 100) return;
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
