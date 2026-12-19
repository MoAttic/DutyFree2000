// SPDX-License-Identifier: GPL-3.0-or-later
// The packet id seam. A native draw registered with the renderer is placed in the GIF stream as an
// A+D write of its id to the register R_NATIVE_DRAW. The write rasterizes the quads into the
// current frame buffer through the same page, block and column layout the guest draws use, so
// native and guest draws land in packet order and a replay of the packets draws the same pixels
// again. An id that was released draws nothing.
#include "gs/gs_state.h"
#include "renderer/r_native.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

uint64_t gs_native_draws, gs_native_missed, gs_native_pixels;

namespace {
using dfs::renderer::Blend;
using dfs::renderer::Filter;
using dfs::renderer::MaterialDef;
using dfs::renderer::Quad;
using dfs::renderer::Texture;
using dfs::renderer::Wrap;

struct Target {
    int psm = PSMCT32;
    uint32_t bp = 0, bw = 1, mask = 0;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0; // inclusive scissor
    int zpsm = PSMZ32;
    uint32_t zbp = 0;
    bool zmask = false;
    uint32_t zmax = 0xFFFFFFFFu;
};

uint32_t expand5(uint32_t v) {
    return (v << 3) | (v >> 2);
}

uint32_t to_rgba(int psm, uint32_t v) {
    switch (psm) {
    case PSMCT24:
        return (v & 0xFFFFFFu) | 0x80000000u;
    case PSMCT16:
    case PSMCT16S:
        return expand5(v & 31) | expand5((v >> 5) & 31) << 8 | expand5((v >> 10) & 31) << 16 |
               ((v >> 15) & 1 ? 0x80000000u : 0u);
    }
    return v;
}

uint32_t from_rgba(int psm, uint32_t c) {
    switch (psm) {
    case PSMCT24:
        return c & 0xFFFFFFu;
    case PSMCT16:
    case PSMCT16S:
        return ((c & 255) >> 3) | (((c >> 8) & 255) >> 3) << 5 | (((c >> 16) & 255) >> 3) << 10 |
               ((c >> 31) & 1) << 15;
    }
    return c;
}

Target make_target() {
    const int ctx = (gs_reg[R_PRIM] >> 9) & 1;
    const uint64_t frame = gs_reg[ctx ? R_FRAME_2 : R_FRAME_1];
    const uint64_t zbuf = gs_reg[ctx ? R_ZBUF_2 : R_ZBUF_1];
    const uint64_t scissor = gs_reg[ctx ? R_SCISSOR_2 : R_SCISSOR_1];
    Target t;
    t.psm = int((frame >> 24) & 63);
    if (t.psm == 0x1B)
        t.psm = PSMCT32;
    t.bp = uint32_t(frame & 0x1FF) * 32;
    t.bw = uint32_t((frame >> 16) & 63);
    if (!t.bw)
        t.bw = 1;
    t.mask = from_rgba(t.psm, uint32_t(frame >> 32));
    t.zpsm = int(((zbuf >> 24) & 15) | 0x30);
    t.zbp = uint32_t(zbuf & 0x1FF) * 32;
    t.zmask = (zbuf >> 32) & 1;
    t.zmax = t.zpsm == PSMZ16 || t.zpsm == PSMZ16S ? 0xFFFFu
             : t.zpsm == PSMZ24                    ? 0xFFFFFFu
                                                   : 0xFFFFFFFFu;
    t.x0 = int(scissor & 0x7FF);
    t.x1 = int((scissor >> 16) & 0x7FF);
    t.y0 = int((scissor >> 32) & 0x7FF);
    t.y1 = int((scissor >> 48) & 0x7FF);
    return t;
}

struct Texel {
    float r, g, b, a;
};

Texel unpack(uint32_t c) {
    return {float(c & 255) / 255.f, float((c >> 8) & 255) / 255.f, float((c >> 16) & 255) / 255.f,
            float(c >> 24) / 255.f};
}

int wrap(int v, int size, Wrap mode) {
    if (mode == Wrap::Repeat) {
        v %= size;
        return v < 0 ? v + size : v;
    }
    return std::clamp(v, 0, size - 1);
}

Texel fetch(const Texture &t, int x, int y, Wrap mode) {
    return unpack(t.texels[size_t(wrap(y, int(t.height), mode)) * t.width +
                           size_t(wrap(x, int(t.width), mode))]);
}

Texel sample(const Texture &t, float u, float v, const MaterialDef &m) {
    if (m.filter == Filter::Nearest)
        return fetch(t, int(std::floor(u)), int(std::floor(v)), m.wrap);
    const float fu = u - 0.5f, fv = v - 0.5f;
    const int ix = int(std::floor(fu)), iy = int(std::floor(fv));
    const float ax = fu - float(ix), ay = fv - float(iy);
    const Texel a = fetch(t, ix, iy, m.wrap), b = fetch(t, ix + 1, iy, m.wrap);
    const Texel c = fetch(t, ix, iy + 1, m.wrap), d = fetch(t, ix + 1, iy + 1, m.wrap);
    auto mix = [&](float p, float q, float r, float s) {
        return (p * (1 - ax) + q * ax) * (1 - ay) + (r * (1 - ax) + s * ax) * ay;
    };
    return {mix(a.r, b.r, c.r, d.r), mix(a.g, b.g, c.g, d.g), mix(a.b, b.b, c.b, d.b),
            mix(a.a, b.a, c.a, d.a)};
}

uint32_t pack_channel(float v) {
    return uint32_t(std::clamp(v, 0.f, 1.f) * 255.f + 0.5f);
}

void draw_quad(const Target &t, const dfs::renderer::NativeDraw &d, const MaterialDef &m,
               const Texture *tex, const Quad &q, uint64_t &pixels) {
    const float span_w = float(t.x1 - t.x0 + 1), span_h = float(t.y1 - t.y0 + 1);
    const float sx = span_w / d.ref_width, sy = span_h / d.ref_height;
    const float fx0 = float(t.x0) + q.x * sx, fy0 = float(t.y0) + q.y * sy;
    const float fx1 = fx0 + q.width * sx, fy1 = fy0 + q.height * sy;
    const float lo_x = std::min(fx0, fx1), hi_x = std::max(fx0, fx1);
    const float lo_y = std::min(fy0, fy1), hi_y = std::max(fy0, fy1);
    if (!(hi_x > lo_x) || !(hi_y > lo_y))
        return;
    const int xa = std::max(t.x0, int(std::floor(lo_x + 0.5f))),
              xb = std::min(t.x1 + 1, int(std::floor(hi_x + 0.5f)));
    const int ya = std::max(t.y0, int(std::floor(lo_y + 0.5f))),
              yb = std::min(t.y1 + 1, int(std::floor(hi_y + 0.5f)));
    const bool flip_x = q.width < 0, flip_y = q.height < 0;
    const float src_w = q.src_width != 0 ? q.src_width : tex ? float(tex->width) : 0.f;
    const float src_h = q.src_height != 0 ? q.src_height : tex ? float(tex->height) : 0.f;
    for (int y = ya; y < yb; ++y) {
        float ty = (float(y) + 0.5f - lo_y) / (hi_y - lo_y);
        if (flip_y)
            ty = 1.f - ty;
        for (int x = xa; x < xb; ++x) {
            float tx = (float(x) + 0.5f - lo_x) / (hi_x - lo_x);
            if (flip_x)
                tx = 1.f - tx;
            Texel c{1, 1, 1, 1};
            if (tex)
                c = sample(*tex, q.src_x + tx * src_w, q.src_y + ty * src_h, m);
            c.r *= q.color[0];
            c.g *= q.color[1];
            c.b *= q.color[2];
            c.a *= q.color[3];
            if (m.blend != Blend::Opaque && c.a <= 0.f)
                continue;
            const uint32_t old = to_rgba(t.psm, gs_px_read(t.psm, t.bp, t.bw, x, y));
            const Texel o = unpack(old);
            Texel n = c;
            if (m.blend == Blend::Alpha) {
                n = {c.r * c.a + o.r * (1 - c.a), c.g * c.a + o.g * (1 - c.a),
                     c.b * c.a + o.b * (1 - c.a), o.a};
            } else if (m.blend == Blend::Add) {
                n = {o.r + c.r * c.a, o.g + c.g * c.a, o.b + c.b * c.a, o.a};
            }
            const uint32_t out = pack_channel(n.r) | pack_channel(n.g) << 8 |
                                 pack_channel(n.b) << 16 | pack_channel(n.a) << 24;
            const uint32_t word = from_rgba(t.psm, out);
            const uint32_t prev = gs_px_read(t.psm, t.bp, t.bw, x, y);
            gs_px_write(t.psm, t.bp, t.bw, x, y, (prev & t.mask) | (word & ~t.mask));
            if (m.depth_write && !t.zmask)
                gs_px_write(t.zpsm, t.zbp, t.bw, x, y, t.zmax);
            ++pixels;
        }
    }
}
} // namespace

void draw_native_id(uint64_t id) {
    const auto *d = dfs::renderer::draw(id);
    const auto *m = d ? dfs::renderer::material(d->material) : nullptr;
    if (!d || !m) {
        ++gs_native_missed;
        return;
    }
    const Texture *tex =
        m->texture == dfs::renderer::kNoTexture ? nullptr : dfs::renderer::texture(m->texture);
    const Target t = make_target();
    if (t.x1 < t.x0 || t.y1 < t.y0)
        return;
    ++gs_native_draws;
    ++gs_vram_gen;
    for (const Quad &q : d->quads)
        draw_quad(t, *d, *m, tex, q, gs_native_pixels);
}
