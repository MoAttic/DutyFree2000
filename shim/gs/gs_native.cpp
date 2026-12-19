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

// Blends one colored pixel into the frame under the mask and writes depth when the material asks.
void put_pixel(const Target &t, const MaterialDef &m, const Texel &c, int x, int y, uint32_t z,
               uint64_t &pixels) {
    const uint32_t old = to_rgba(t.psm, gs_px_read(t.psm, t.bp, t.bw, x, y));
    const Texel o = unpack(old);
    Texel n = c;
    if (m.blend == Blend::Alpha) {
        n = {c.r * c.a + o.r * (1 - c.a), c.g * c.a + o.g * (1 - c.a), c.b * c.a + o.b * (1 - c.a),
             o.a};
    } else if (m.blend == Blend::Add) {
        n = {o.r + c.r * c.a, o.g + c.g * c.a, o.b + c.b * c.a, o.a};
    }
    const uint32_t out = pack_channel(n.r) | pack_channel(n.g) << 8 | pack_channel(n.b) << 16 |
                         pack_channel(n.a) << 24;
    const uint32_t word = from_rgba(t.psm, out);
    const uint32_t prev = gs_px_read(t.psm, t.bp, t.bw, x, y);
    gs_px_write(t.psm, t.bp, t.bw, x, y, (prev & t.mask) | (word & ~t.mask));
    if (m.depth_write && !t.zmask)
        gs_px_write(t.zpsm, t.zbp, t.bw, x, y, z);
    ++pixels;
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
            put_pixel(t, m, c, x, y, t.zmax, pixels);
        }
    }
}

// A vertex after the matrices: x y z w in clip space with its attributes.
struct ClipVertex {
    float p[4];
    float u, v, r, g, b, a;
};

// A vertex in pixels. The attributes are divided by w, so they interpolate linearly on screen and
// divide back to the perspective correct value at each pixel.
struct ScreenVertex {
    double x, y, z, iw;
    double u, v, r, g, b, a;
};

void multiply(const float *a, const float *b, float *out) {
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col) {
            float s = 0;
            for (int k = 0; k < 4; ++k)
                s += a[row * 4 + k] * b[k * 4 + col];
            out[row * 4 + col] = s;
        }
}

ClipVertex to_clip(const float *m, const dfs::renderer::Vertex &v) {
    ClipVertex c;
    for (int j = 0; j < 4; ++j)
        c.p[j] = v.x * m[j] + v.y * m[4 + j] + v.z * m[8 + j] + m[12 + j];
    c.u = v.u, c.v = v.v, c.r = v.r, c.g = v.g, c.b = v.b, c.a = v.a;
    return c;
}

ClipVertex mix_clip(const ClipVertex &a, const ClipVertex &b, float t) {
    ClipVertex c;
    for (int i = 0; i < 4; ++i)
        c.p[i] = a.p[i] + (b.p[i] - a.p[i]) * t;
    c.u = a.u + (b.u - a.u) * t, c.v = a.v + (b.v - a.v) * t;
    c.r = a.r + (b.r - a.r) * t, c.g = a.g + (b.g - a.g) * t;
    c.b = a.b + (b.b - a.b) * t, c.a = a.a + (b.a - a.a) * t;
    return c;
}

// Plane 0 is the near plane, clip z at 0. Plane 1 keeps w positive so the divide is safe.
float plane_distance(int plane, const ClipVertex &c) {
    return plane == 0 ? c.p[2] : c.p[3] - 1e-6f;
}

// Sutherland Hodgman against one plane. The output holds at most n + 1 vertices.
int clip_plane(int plane, const ClipVertex *in, int n, ClipVertex *out) {
    int count = 0;
    for (int i = 0; i < n; ++i) {
        const ClipVertex &a = in[i], &b = in[(i + 1) % n];
        const float da = plane_distance(plane, a), db = plane_distance(plane, b);
        if (da >= 0)
            out[count++] = a;
        if ((da >= 0) != (db >= 0))
            out[count++] = mix_clip(a, b, da / (da - db));
    }
    return count;
}

bool top_left(double ax, double ay, double bx, double by) {
    return by < ay || (by == ay && bx > ax);
}

// Fills one triangle. Front faces wind counter clockwise with y up, which is a negative area in
// pixels. Pixel centers inside it draw, and the top left rule gives a shared edge to one triangle
// only, so a blended mesh never doubles its seams.
void raster_triangle(const Target &t, const MaterialDef &m, const Texture *tex,
                     dfs::renderer::Cull cull, ScreenVertex s0, ScreenVertex s1, ScreenVertex s2,
                     uint64_t &pixels) {
    double area = (s1.x - s0.x) * (s2.y - s0.y) - (s2.x - s0.x) * (s1.y - s0.y);
    if (!std::isfinite(area) || area == 0)
        return;
    const bool front = area < 0;
    if ((cull == dfs::renderer::Cull::Back && !front) ||
        (cull == dfs::renderer::Cull::Front && front))
        return;
    // The edge functions below are positive inside when the area is positive, so a front face swaps
    // two vertices.
    if (front)
        std::swap(s1, s2);
    area = std::abs(area);
    constexpr double kLimit = 1e6;
    const double lo_x = std::min({s0.x, s1.x, s2.x}), hi_x = std::max({s0.x, s1.x, s2.x});
    const double lo_y = std::min({s0.y, s1.y, s2.y}), hi_y = std::max({s0.y, s1.y, s2.y});
    const int xa = std::max(t.x0, int(std::ceil(std::clamp(lo_x - 0.5, -kLimit, kLimit))));
    const int xb = std::min(t.x1, int(std::floor(std::clamp(hi_x - 0.5, -kLimit, kLimit))));
    const int ya = std::max(t.y0, int(std::ceil(std::clamp(lo_y - 0.5, -kLimit, kLimit))));
    const int yb = std::min(t.y1, int(std::floor(std::clamp(hi_y - 0.5, -kLimit, kLimit))));
    const bool tl0 = top_left(s1.x, s1.y, s2.x, s2.y), tl1 = top_left(s2.x, s2.y, s0.x, s0.y),
               tl2 = top_left(s0.x, s0.y, s1.x, s1.y);
    auto edge = [](const ScreenVertex &a, const ScreenVertex &b, double px, double py) {
        return (b.x - a.x) * (py - a.y) - (b.y - a.y) * (px - a.x);
    };
    auto inside = [](double e, bool tl) { return e > 0 || (e == 0 && tl); };
    for (int y = ya; y <= yb; ++y) {
        for (int x = xa; x <= xb; ++x) {
            const double px = double(x) + 0.5, py = double(y) + 0.5;
            const double e0 = edge(s1, s2, px, py), e1 = edge(s2, s0, px, py),
                         e2 = edge(s0, s1, px, py);
            if (!inside(e0, tl0) || !inside(e1, tl1) || !inside(e2, tl2))
                continue;
            const double b0 = e0 / area, b1 = e1 / area, b2 = e2 / area;
            const double depth = b0 * s0.z + b1 * s1.z + b2 * s2.z;
            if (!(depth >= 0.0 && depth <= 1.0))
                continue; // behind the near plane or past the far plane
            // A nearer pixel has the larger Z, as the guest draws it.
            const double zf = std::clamp((1.0 - depth) * double(t.zmax) + 0.5, 0.0, double(t.zmax));
            const uint32_t z = uint32_t(zf);
            if (m.depth_test && z < (gs_px_read(t.zpsm, t.zbp, t.bw, x, y) & t.zmax))
                continue;
            const double iw = b0 * s0.iw + b1 * s1.iw + b2 * s2.iw;
            if (!(iw > 0))
                continue;
            auto at = [&](double ScreenVertex::*field) {
                return (b0 * s0.*field + b1 * s1.*field + b2 * s2.*field) / iw;
            };
            Texel c{float(at(&ScreenVertex::r)), float(at(&ScreenVertex::g)),
                    float(at(&ScreenVertex::b)), float(at(&ScreenVertex::a))};
            if (tex) {
                const Texel s = sample(*tex, float(at(&ScreenVertex::u) * double(tex->width)),
                                       float(at(&ScreenVertex::v) * double(tex->height)), m);
                c = {c.r * s.r, c.g * s.g, c.b * s.b, c.a * s.a};
            }
            if (m.blend != Blend::Opaque && c.a <= 0.f)
                continue;
            put_pixel(t, m, c, x, y, z, pixels);
        }
    }
}

ScreenVertex to_screen(const Target &t, const ClipVertex &c) {
    const double iw = 1.0 / double(c.p[3]);
    const double span_w = double(t.x1 - t.x0 + 1), span_h = double(t.y1 - t.y0 + 1);
    ScreenVertex s;
    s.x = double(t.x0) + (double(c.p[0]) * iw * 0.5 + 0.5) * span_w;
    s.y = double(t.y0) + (0.5 - double(c.p[1]) * iw * 0.5) * span_h;
    s.z = double(c.p[2]) * iw;
    s.iw = iw;
    s.u = double(c.u) * iw, s.v = double(c.v) * iw;
    s.r = double(c.r) * iw, s.g = double(c.g) * iw, s.b = double(c.b) * iw, s.a = double(c.a) * iw;
    return s;
}

void draw_mesh(const Target &t, const dfs::renderer::MeshDraw &d, const dfs::renderer::Mesh &mesh,
               const MaterialDef &m, const Texture *tex, uint64_t &pixels) {
    float matrix[16];
    multiply(d.model, d.view_projection, matrix);
    const size_t count = mesh.indices.empty() ? mesh.vertices.size() : mesh.indices.size();
    auto vertex = [&](size_t i) -> const dfs::renderer::Vertex & {
        return mesh.vertices[mesh.indices.empty() ? i : mesh.indices[i]];
    };
    for (size_t i = 0; i + 2 < count; i += 3) {
        ClipVertex a[8] = {to_clip(matrix, vertex(i)), to_clip(matrix, vertex(i + 1)),
                           to_clip(matrix, vertex(i + 2))};
        ClipVertex b[8];
        int n = clip_plane(0, a, 3, b);
        if (n < 3)
            continue;
        n = clip_plane(1, b, n, a);
        if (n < 3)
            continue;
        ScreenVertex s[8];
        for (int k = 0; k < n; ++k)
            s[k] = to_screen(t, a[k]);
        for (int k = 1; k + 1 < n; ++k)
            raster_triangle(t, m, tex, d.cull, s[0], s[k], s[k + 1], pixels);
    }
}
} // namespace

void draw_native_id(uint64_t id) {
    const auto *d = dfs::renderer::draw(id);
    const auto *m = d ? dfs::renderer::material(d->material) : nullptr;
    const auto *mesh =
        d && d->kind == dfs::renderer::DrawKind::Mesh ? dfs::renderer::mesh(d->mesh.mesh) : nullptr;
    if (!d || !m || (d->kind == dfs::renderer::DrawKind::Mesh && !mesh)) {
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
    if (mesh) {
        draw_mesh(t, d->mesh, *mesh, *m, tex, gs_native_pixels);
        return;
    }
    for (const Quad &q : d->quads)
        draw_quad(t, *d, *m, tex, q, gs_native_pixels);
}
