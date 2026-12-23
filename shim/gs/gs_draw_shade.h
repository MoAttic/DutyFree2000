// SPDX-License-Identifier: GPL-3.0-or-later
// The per pixel shading pipeline, internal to shim/gs.
#pragma once
#include "gs/gs_draw_sample.h"
#include "gs/gs_draw_target.h"
#include <algorithm>

namespace dfs::gs_draw {
/** Runs the whole pixel pipeline for one fragment: depth and alpha tests, texture function, fog,
 * blend, dither and the masked write. The fetch callable supplies the texel only when the pixel
 * survives the early tests. */
template <class Fetch>
inline void shade(const Target &T, const Scanline &line, int x, int y, uint32_t z, float r, float g,
                  float b, float a, float f, Fetch fetch) {
    z = std::min(z, T.zmax);
    const bool test_depth = T.zte && T.ztst != 1;
    GsPixelLocation depth{};
    if (test_depth || !T.zmsk)
        depth = line.depth.at(x);
    auto rejected = [&] {
        const uint32_t old = (gs_vram[depth.word] >> depth.shift) & depth.mask;
        if (T.ztst && (z > old || (T.ztst == 2 && z == old)))
            return false;
        ++g_ztest_fail;
        return true;
    };
    // Keep the order of failure counters when either alpha test can reject.
    const bool early = !T.date && (!T.ate || T.atst == 1);
    if (test_depth && early && rejected())
        return;
    // texture
    float tr = r, tg = g, tb = b, ta = a;
    if (T.tme) {
        float cr, cg, cb, ca;
        fetch(cr, cg, cb, ca);
        if (!T.tex.tcc)
            ca = a;
        switch (T.tex.tfx) {
        case 0:
            tr = cr * r / 128.0f;
            tg = cg * g / 128.0f;
            tb = cb * b / 128.0f;
            ta = T.tex.tcc ? ca * a / 128.0f : a;
            break;
        case 1:
            tr = cr;
            tg = cg;
            tb = cb;
            ta = T.tex.tcc ? ca : a;
            break;
        case 2:
            tr = cr * r / 128.0f + a;
            tg = cg * g / 128.0f + a;
            tb = cb * b / 128.0f + a;
            ta = T.tex.tcc ? ca + a : a;
            break;
        default:
            tr = cr * r / 128.0f + a;
            tg = cg * g / 128.0f + a;
            tb = cb * b / 128.0f + a;
            ta = T.tex.tcc ? ca : a;
            break;
        }
        auto cl = [](float v) { return v < 0 ? 0.0f : (v > 255 ? 255.0f : v); };
        tr = cl(tr);
        tg = cl(tg);
        tb = cl(tb);
        ta = cl(ta);
    }
    if (T.fge) {
        float ff = f / 255.0f;
        tr = ff * tr + (1 - ff) * (T.fogcol & 255);
        tg = ff * tg + (1 - ff) * ((T.fogcol >> 8) & 255);
        tb = ff * tb + (1 - ff) * ((T.fogcol >> 16) & 255);
    }
    int ia = (int)ta;
    // alpha test
    const uint32_t alpha = static_cast<uint32_t>(ia) & 255;
    const bool blend = T.abe && (!T.pabe || (alpha & 128));
    bool fb_write = true, z_write = true, rgb_only = false;
    if (T.ate) {
        if (!atest(T.atst, alpha, T.aref)) {
            ++g_atest_fail;
            switch (T.afail) {
            case 0:
                return;
            case 1:
                z_write = false;
                break;
            case 2:
                fb_write = false;
                break;
            default:
                rgb_only = true;
                z_write = false;
                break;
            }
        }
    }
    // destination alpha test
    const bool read_dst =
        T.date ||
        (fb_write && (T.fbmask || rgb_only ||
                      (blend && (T.ab_a == 1 || T.ab_b == 1 || T.ab_c == 1 || T.ab_d == 1))));
    const auto location = line.frame.at(x);
    uint32_t &word = gs_vram[location.word];
    uint32_t dpx = read_dst ? (word >> location.shift) & location.mask : 0;
    uint32_t dst = read_dst ? to_rgba(T.fpsm, dpx) : 0;
    if (T.date) {
        int da = T.fpsm == PSMCT32 ? (dst >> 31)
                                   : (T.fpsm == PSMCT16 || T.fpsm == PSMCT16S ? (dst >> 31) : 1);
        if (da != (int)T.datm)
            return;
    }
    if (test_depth && !early && rejected())
        return;
    // Source-only blend. No destination channels participate in this equation.
    if (blend && fb_write && T.ab_a == 0 && T.ab_b == 2 && T.ab_c == 0 && T.ab_d == 2) {
        const float weight = alpha / 128.0f;
        tr *= weight;
        tg *= weight;
        tb *= weight;
        ++g_blended;
    } else if (blend && fb_write) {
        float sc[3] = {tr, tg, tb},
              dc[3] = {(float)(dst & 255), (float)((dst >> 8) & 255), (float)((dst >> 16) & 255)};
        float asrc = (float)(ia & 255), adst = T.fpsm == PSMCT32 ? (float)(dst >> 24) : 128.0f;
        float cf = T.ab_c == 0 ? asrc : (T.ab_c == 1 ? adst : (float)T.fix);
        float out[3];
        for (int k = 0; k < 3; ++k) {
            float A = T.ab_a == 0 ? sc[k] : (T.ab_a == 1 ? dc[k] : 0),
                  B = T.ab_b == 0 ? sc[k] : (T.ab_b == 1 ? dc[k] : 0),
                  D = T.ab_d == 0 ? sc[k] : (T.ab_d == 1 ? dc[k] : 0);
            out[k] = (A - B) * cf / 128.0f + D;
        }
        tr = out[0];
        tg = out[1];
        tb = out[2];
        ++g_blended;
    }
    if (fb_write) {
        const int d = T.dither ? T.dither_matrix[y & 3][x & 3] : 0;
        auto channel = [&](float value) -> uint32_t {
            int component = static_cast<int>(value) + d;
            return T.colclamp ? std::clamp(component, 0, 255) : (component & 255);
        };
        uint32_t src = channel(tr) | channel(tg) << 8 | channel(tb) << 16 | alpha << 24;
        if (T.fba)
            src |= 0x80000000u;
        uint32_t px = from_rgba(T.fpsm, src);
        const uint32_t mask = T.fbmask | (rgb_only ? T.alpha_mask : 0);
        px = (px & ~mask) | (dpx & mask);
        word =
            (word & ~(location.mask << location.shift)) | ((px & location.mask) << location.shift);
        ++gs_pixels_drawn;
    }
    if (z_write && !T.zmsk)
        store_pixel(depth, z);
}

/** Shades a pixel whose texture position is already in texels. */
inline void put_pixel(const Target &T, const Scanline &line, int x, int y, uint32_t z, float r,
                      float g, float b, float a, float f, float u, float v, float lod) {
    shade(T, line, x, y, z, r, g, b, a, f, [&](float &cr, float &cg, float &cb, float &ca) {
        sample(T.tex, u, v, lod, cr, cg, cb, ca);
    });
}

/** Tells whether a pixel lies inside the scissor rectangle. */
inline bool in_scissor(const Target &T, int x, int y) {
    return x >= T.sx0 && x <= T.sx1 && y >= T.sy0 && y <= T.sy1;
}

/** Gives 1 over Q, or 0 for a Q of zero. */
inline float inverse_q(float q) {
    return q != 0 ? 1.0f / q : 0;
}

/** Shades a pixel whose texture position still needs the perspective divide and the level of
 * detail. */
inline void put_vertex_pixel(const Target &T, const Scanline &line, int x, int y, uint32_t z,
                             float r, float g, float b, float a, float f, float s, float t, float q,
                             bool uv) {
    // Reject hidden pixels before the perspective divide and LOD calculation.
    shade(T, line, x, y, z, r, g, b, a, f, [&](float &cr, float &cg, float &cb, float &ca) {
        if (!uv) {
            const float iq = inverse_q(q);
            s = s * iq * T.tex.levels[0].w;
            t = t * iq * T.tex.levels[0].h;
        }
        sample(T.tex, s, t, texture_lod(T.tex, q, uv), cr, cg, cb, ca);
    });
}
} // namespace dfs::gs_draw
