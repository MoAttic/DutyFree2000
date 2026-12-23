// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_gpu_soft.h"
#include "sys_overlay.h"
#include "sys_soft_canvas.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>

namespace dfs::sys {
namespace {
/** The guest byte that stands for one in a vertex color and in an alpha. */
constexpr float kGuestOne = 128.0f;
/** Scales a color of guest units, where 128 is one, to the 0 to 1 range of a stored byte. */
constexpr float kGuestToStored = kGuestOne / kChannelMaxFloat;
/** Half of a unit: the center of a pixel and the rounding bias of a sample. */
constexpr float kHalf = 0.5f;
/** The largest texture coordinate in texels a sample accepts, which keeps float to int safe. */
constexpr float kCoordLimit = 16777216.0f;
/** A q below this is treated as one, so a flat primitive with no q still samples. */
constexpr float kMinQ = 1e-12f;
/** The black opaque pixel that borders and a cleared canvas hold. */
constexpr uint32_t kBlackPixel = kOpaqueAlphaMask;

/** The color channels a blend weighs: red, green and blue. */
constexpr uint32_t kRgbChannelCount = 3;

/** The corners of a triangle. */
constexpr size_t kCorners = 3;

/** A color or a set of four values in red, green, blue, alpha order. */
struct Color {
    float r, g, b, a;
};

/** The attributes a vertex carries beyond its position, in the order the interpolator keeps them.
 */
enum Attribute : size_t { kS, kT, kQ, kR, kG, kB, kA, kFog, kAttributeCount };
/** The attribute values of one corner or one pixel. */
using Attributes = std::array<float, kAttributeCount>;

/** A vertex placed in target pixels with its attributes already divided by w. */
struct RasterVertex {
    float x, y, depth, inv_w;
    Attributes attr;
};
/** Three raster vertices. */
using Triangle = std::array<RasterVertex, kCorners>;
/** The barycentric weights of a pixel, one per corner. */
using Weights = std::array<float, kCorners>;

/** Unpacks 0xAABBGGRR into four floats of 0 to 1. */
Color unpack(uint32_t px) {
    return {float(px & kChannelMax) / kChannelMaxFloat,
            float((px >> kGreenShiftBits) & kChannelMax) / kChannelMaxFloat,
            float((px >> kBlueShiftBits) & kChannelMax) / kChannelMaxFloat,
            float(px >> kAlphaShiftBits) / kChannelMaxFloat};
}

/** Rounds one channel of 0 to 1 to a byte. */
uint32_t to_byte(float v) {
    return uint32_t(std::lround(std::clamp(v, 0.0f, 1.0f) * kChannelMaxFloat));
}

/** Packs four floats of 0 to 1 into 0xAABBGGRR. */
uint32_t pack(const Color &c) {
    return to_byte(c.r) | (to_byte(c.g) << kGreenShiftBits) | (to_byte(c.b) << kBlueShiftBits) |
           (to_byte(c.a) << kAlphaShiftBits);
}

/** Tells whether a value passes a comparison against a reference. */
bool passes(GpuCompare mode, float value, float reference) {
    switch (mode) {
    case GpuCompare::Never:
        return false;
    case GpuCompare::Always:
        return true;
    case GpuCompare::Less:
        return value < reference;
    case GpuCompare::LessEqual:
        return value <= reference;
    case GpuCompare::Equal:
        return value == reference;
    case GpuCompare::GreaterEqual:
        return value >= reference;
    case GpuCompare::Greater:
        return value > reference;
    case GpuCompare::NotEqual:
        return value != reference;
    }
    return false;
}

/** The size of one mip level of a texture. */
Size level_size(Size base, uint32_t level) {
    return {std::max(1, base.w >> level), std::max(1, base.h >> level)};
}

/** The region limits of one axis, scaled to a target copy that has another resolution. */
struct Limits {
    int lo, hi;
};

/** Maps a texel index onto the texture with one of the four wrap modes. */
int wrap_index(int i, int n, GpuWrap mode, Limits region) {
    switch (mode) {
    case GpuWrap::Repeat: {
        const int m = i % n;
        return m < 0 ? m + n : m;
    }
    case GpuWrap::Clamp:
        return std::clamp(i, 0, n - 1);
    case GpuWrap::RegionClamp:
        return std::clamp(i, std::clamp(region.lo, 0, n - 1), std::clamp(region.hi, 0, n - 1));
    case GpuWrap::RegionRepeat:
        return std::clamp((i & region.lo) | region.hi, 0, n - 1);
    }
    return 0;
}

/** Scales a region limit pair to the texels of a target copy. */
Limits scaled_limits(int lo, int hi, GpuWrap mode, float scale) {
    if (mode != GpuWrap::RegionClamp || scale == 1.0f) {
        return {lo, hi};
    }
    return {int(float(lo) * scale), int(float(hi + 1) * scale) - 1};
}

/** The region limits of both axes of a sampler, scaled once for the draw. */
struct SampleLimits {
    Limits u, v;
};

/** Reads the limits of a sampler for the texels it reads. */
SampleLimits limits_of(const GpuSampler &s) {
    return {scaled_limits(s.min_u, s.max_u, s.wrap_u, s.uv_scale),
            scaled_limits(s.min_v, s.max_v, s.wrap_v, s.uv_scale)};
}

/** Reads one texel with the wrap of the sampler. */
Color fetch(const SoftTexture &tex, const GpuSampler &s, const SampleLimits &lim, int x, int y) {
    const int wx = wrap_index(x, tex.size.w, s.wrap_u, lim.u);
    const int wy = wrap_index(y, tex.size.h, s.wrap_v, lim.v);
    return unpack(tex.levels[0][size_t(wy) * size_t(tex.size.w) + size_t(wx)]);
}

/** Mixes two colors, a being the weight of the second. */
Color mix(const Color &x, const Color &y, float a) {
    return {x.r + (y.r - x.r) * a, x.g + (y.g - x.g) * a, x.b + (y.b - x.b) * a,
            x.a + (y.a - x.a) * a};
}

/** Samples the texture at u and v of 0 to 1, nearest or bilinear. */
Color sample(const SoftTexture &tex, const GpuSampler &s, const SampleLimits &lim, float u,
             float v) {
    const float fx = std::clamp(u * float(tex.size.w), -kCoordLimit, kCoordLimit);
    const float fy = std::clamp(v * float(tex.size.h), -kCoordLimit, kCoordLimit);
    if (!s.linear) {
        return fetch(tex, s, lim, int(std::floor(fx)), int(std::floor(fy)));
    }
    const float bx = fx - kHalf, by = fy - kHalf;
    const int x0 = int(std::floor(bx)), y0 = int(std::floor(by));
    const float ax = bx - float(x0), ay = by - float(y0);
    const Color top = mix(fetch(tex, s, lim, x0, y0), fetch(tex, s, lim, x0 + 1, y0), ax);
    const Color bottom =
        mix(fetch(tex, s, lim, x0, y0 + 1), fetch(tex, s, lim, x0 + 1, y0 + 1), ax);
    return mix(top, bottom, ay);
}

/** Combines the texel with the fragment color as the texture function says. Alpha is in guest
 *  units, where 128 is one. */
Color apply_texture(const GpuSampler &s, const SoftTexture &tex, const SampleLimits &lim,
                    const Attributes &in) {
    const float q = std::fabs(in[kQ]) > kMinQ ? in[kQ] : 1.0f;
    const Color t = sample(tex, s, lim, in[kS] / q, in[kT] / q);
    const float ta = t.a / kGuestToStored;
    const float fa = in[kA];
    const bool tcc = s.alpha_from_texture;
    switch (s.function) {
    case GpuTexFunction::Modulate:
        return {t.r * in[kR], t.g * in[kG], t.b * in[kB], tcc ? ta * fa : fa};
    case GpuTexFunction::Decal:
        return {t.r, t.g, t.b, tcc ? ta : fa};
    case GpuTexFunction::Highlight:
        return {t.r * in[kR] + fa * kGuestToStored, t.g * in[kG] + fa * kGuestToStored,
                t.b * in[kB] + fa * kGuestToStored, tcc ? ta + fa : fa};
    case GpuTexFunction::Highlight2:
        return {t.r * in[kR] + fa * kGuestToStored, t.g * in[kG] + fa * kGuestToStored,
                t.b * in[kB] + fa * kGuestToStored, tcc ? ta : fa};
    }
    return {0, 0, 0, 0};
}

/** Runs the fragment stage: texture, fog, alpha test and the forced alpha bit. A discarded
 *  fragment returns false. The color leaves with alpha in guest units. */
bool shade(const GpuPipeline &p, const SoftTexture *tex, const SampleLimits &lim,
           const Attributes &in, Color &out) {
    out = {in[kR] * kGuestToStored, in[kG] * kGuestToStored, in[kB] * kGuestToStored, in[kA]};
    if (p.textured && tex) {
        out = apply_texture(p.sampler, *tex, lim, in);
    }
    if (p.fog) {
        const float f = std::clamp(in[kFog] / kChannelMaxFloat, 0.0f, 1.0f);
        const Color fog{p.fog_color[0], p.fog_color[1], p.fog_color[2], out.a};
        out = mix(fog, out, f);
    }
    if (p.alpha_test.enabled && !passes(p.alpha_test.compare, out.a, p.alpha_test.reference)) {
        return false;
    }
    if (p.force_alpha_bit) {
        out.a = 1.0f;
    }
    return true;
}

/** The weight a blend term takes. */
float blend_factor(GpuBlendFactor f, const Color &src, const Color &dst, float constant) {
    switch (f) {
    case GpuBlendFactor::Zero:
        return 0.0f;
    case GpuBlendFactor::One:
        return 1.0f;
    case GpuBlendFactor::SourceAlpha:
        return src.a;
    case GpuBlendFactor::OneMinusSourceAlpha:
        return 1.0f - src.a;
    case GpuBlendFactor::DestinationAlpha:
        return dst.a;
    case GpuBlendFactor::OneMinusDestinationAlpha:
        return 1.0f - dst.a;
    case GpuBlendFactor::Constant:
        return constant;
    case GpuBlendFactor::OneMinusConstant:
        return 1.0f - constant;
    }
    return 0.0f;
}

/** Combines one channel of the weighted source and destination with the blend equation. */
float blend_channel(GpuBlendEquation eq, float src, float dst) {
    switch (eq) {
    case GpuBlendEquation::Add:
        return src + dst;
    case GpuBlendEquation::Subtract:
        return src - dst;
    case GpuBlendEquation::ReverseSubtract:
        return dst - src;
    }
    return src;
}

/** Blends the fragment over the pixel and clamps to the stored range. Alpha is the source alpha. */
Color blend_pixel(const GpuBlend &b, Color src, const Color &dst) {
    src.r = std::clamp(src.r, 0.0f, 1.0f);
    src.g = std::clamp(src.g, 0.0f, 1.0f);
    src.b = std::clamp(src.b, 0.0f, 1.0f);
    src.a = std::clamp(src.a, 0.0f, 1.0f);
    if (!b.enabled) {
        return src;
    }
    const float constant = std::clamp(b.constant, 0.0f, 1.0f);
    const float fs = blend_factor(b.source, src, dst, constant);
    const float fd = blend_factor(b.destination, src, dst, constant);
    const auto channel = [&](float s, float d) {
        return std::clamp(blend_channel(b.equation, s * fs, d * fd), 0.0f, 1.0f);
    };
    return {channel(src.r, dst.r), channel(src.g, dst.g), channel(src.b, dst.b), src.a};
}

/** Keeps the channels the mask does not write. */
Color masked(const GpuColorMask &m, const Color &fresh, const Color &old) {
    return {m.r ? fresh.r : old.r, m.g ? fresh.g : old.g, m.b ? fresh.b : old.b,
            m.a ? fresh.a : old.a};
}

/** The edge function of a to b at a point, positive inside a triangle of positive area. */
float edge(const RasterVertex &a, const RasterVertex &b, float px, float py) {
    return (b.x - a.x) * (py - a.y) - (b.y - a.y) * (px - a.x);
}

/** Tells whether an edge is a top or a left edge of a triangle of positive area. */
bool top_left(const RasterVertex &a, const RasterVertex &b) {
    const float dx = b.x - a.x, dy = b.y - a.y;
    return (dy == 0.0f && dx > 0.0f) || dy < 0.0f;
}

/** Everything the pixel loop of one triangle reads. */
struct DrawContext {
    SoftSurface *color;
    SoftSurface *depth;
    const GpuPipeline *pipeline;
    const SoftTexture *texture;
    SampleLimits limits;
    Triangle tri;
    float area;
    float inv_area;
    /** Set when every corner carries the same attributes, so the fragment color is one value. */
    bool constant;
    /** The shaded fragment of a constant triangle, and whether its alpha test lets it through. */
    Color fragment;
    bool visible;
    /** Set when a constant fragment replaces the pixel outright: no blend and every channel
     * written.
     */
    bool replaces;
    uint32_t packed;
    /** Set when a constant fragment blends with factors that do not read the pixel's alpha, so each
     *  channel is the source term plus the pixel scaled by one weight. */
    bool blends_fast;
    std::array<float, kRgbChannelCount> source_term;
    float dest_weight;
    uint32_t alpha_bits;
};

/** Interpolates the attributes at the barycentric weights with perspective correction. */
Attributes interpolate(const Triangle &t, const Weights &l) {
    float wsum = 0;
    Attributes out{};
    for (size_t i = 0; i < t.size(); ++i) {
        const float w = l[i];
        wsum += w * t[i].inv_w;
        for (size_t k = 0; k < kAttributeCount; ++k) {
            out[k] += w * t[i].attr[k];
        }
    }
    const float inv = wsum != 0.0f ? 1.0f / wsum : 0.0f;
    for (auto &v : out) {
        v *= inv;
    }
    return out;
}

/** Tests the depth of a covered pixel and returns false when it fails. */
bool depth_passes(const DrawContext &ctx, size_t index, float depth) {
    const GpuDepth &d = ctx.pipeline->depth;
    if (!(d.test || d.write)) {
        return true;
    }
    const GpuCompare mode = d.test ? d.compare : GpuCompare::Always;
    return passes(mode, depth, ctx.depth->depth[index]);
}

/** Reads one channel of a stored pixel as 0 to 1. */
float channel_of(uint32_t px, uint32_t shift) {
    return float((px >> shift) & kChannelMax) / kChannelMaxFloat;
}

/** Blends the constant fragment of a triangle over one stored pixel and writes the channels the
 *  mask lets through. It does what blend_pixel and masked do, with the weights worked out once. */
void blend_constant(const DrawContext &ctx, size_t index) {
    const GpuPipeline &p = *ctx.pipeline;
    const uint32_t old = ctx.color->color[index];
    uint32_t out = 0;
    const bool write[kRgbChannelCount] = {p.mask.r, p.mask.g, p.mask.b};
    for (uint32_t c = 0; c < kRgbChannelCount; ++c) {
        const uint32_t shift = c * kGreenShiftBits;
        if (!write[c]) {
            out |= old & (kChannelMax << shift);
            continue;
        }
        const float weighted = channel_of(old, shift) * ctx.dest_weight;
        const float v = blend_channel(p.blend.equation, ctx.source_term[c], weighted);
        out |= to_byte(v) << shift;
    }
    out |= p.mask.a ? ctx.alpha_bits : (old & kOpaqueAlphaMask);
    ctx.color->color[index] = out;
}

/** Stores a depth the pixel earned when the pipeline writes depth. */
void commit_depth(const DrawContext &ctx, size_t index, float depth) {
    if (ctx.pipeline->depth.write) {
        ctx.depth->depth[index] = depth;
    }
}

/** Blends a shaded fragment over the stored pixel and writes the channels the mask lets through. */
void store_blended(const DrawContext &ctx, size_t index, const Color &src) {
    const Color old = unpack(ctx.color->color[index]);
    ctx.color->color[index] =
        pack(masked(ctx.pipeline->mask, blend_pixel(ctx.pipeline->blend, src, old), old));
}

/** Writes a pixel of a triangle whose corners carry one value, which was shaded once. */
void write_constant(const DrawContext &ctx, size_t index, float depth) {
    if (!ctx.visible) {
        return;
    }
    if (ctx.replaces) {
        ctx.color->color[index] = ctx.packed;
    } else if (ctx.blends_fast) {
        blend_constant(ctx, index);
    } else {
        store_blended(ctx, index, ctx.fragment);
    }
    commit_depth(ctx, index, depth);
}

/** Shades and writes a pixel whose attributes vary over the triangle. */
void write_varying(const DrawContext &ctx, size_t index, const Weights &l, float depth) {
    Color src{};
    const Attributes in = interpolate(ctx.tri, l);
    if (!shade(*ctx.pipeline, ctx.texture, ctx.limits, in, src)) {
        return;
    }
    if (ctx.pipeline->blend.enabled) {
        src.r *= ctx.pipeline->blend.source_scale;
        src.g *= ctx.pipeline->blend.source_scale;
        src.b *= ctx.pipeline->blend.source_scale;
    }
    store_blended(ctx, index, src);
    commit_depth(ctx, index, depth);
}

/** Shades, tests and writes one covered pixel. */
void write_pixel(const DrawContext &ctx, int x, int y, const Weights &l) {
    const size_t index = size_t(y) * size_t(ctx.color->size.w) + size_t(x);
    const float depth = l[0] * ctx.tri[0].depth + l[1] * ctx.tri[1].depth + l[2] * ctx.tri[2].depth;
    if (depth < 0.0f || depth > 1.0f || !depth_passes(ctx, index, depth)) {
        return;
    }
    if (ctx.constant) {
        write_constant(ctx, index, depth);
    } else {
        write_varying(ctx, index, l, depth);
    }
}

/** Tells whether a weight covers its pixel, including the tie of a shared edge. */
bool covers(float weight, bool owns_edge) {
    return weight > 0.0f || (weight == 0.0f && owns_edge);
}

/** The pixels a triangle can touch, clipped to the target and the scissor. */
struct PixelRange {
    int x0, y0, x1, y1;
};

/** Bounds the triangle in pixels and clips it, the end values being exclusive. */
PixelRange bounds(const Triangle &t, Size size, Rect scissor) {
    const float lox = std::min({t[0].x, t[1].x, t[2].x}), hix = std::max({t[0].x, t[1].x, t[2].x});
    const float loy = std::min({t[0].y, t[1].y, t[2].y}), hiy = std::max({t[0].y, t[1].y, t[2].y});
    Rect clip{0, 0, size.w, size.h};
    if (scissor.w > 0 && scissor.h > 0) {
        clip = {std::max(0, scissor.x), std::max(0, scissor.y),
                std::min(size.w, scissor.x + scissor.w) - std::max(0, scissor.x),
                std::min(size.h, scissor.y + scissor.h) - std::max(0, scissor.y)};
    }
    const float limit = kCoordLimit;
    return {std::max(clip.x, int(std::floor(std::clamp(lox, -limit, limit)))),
            std::max(clip.y, int(std::floor(std::clamp(loy, -limit, limit)))),
            std::min(clip.x + clip.w, int(std::ceil(std::clamp(hix, -limit, limit))) + 1),
            std::min(clip.y + clip.h, int(std::ceil(std::clamp(hiy, -limit, limit))) + 1)};
}

/** Tells whether two attribute sets are the same value. */
bool same_attributes(const RasterVertex &a, const RasterVertex &b) {
    return a.inv_w == b.inv_w && a.attr == b.attr;
}

/** Tells whether a blend weight reads the alpha of the pixel under the fragment. */
bool depends_on_pixel(GpuBlendFactor f) {
    return f == GpuBlendFactor::DestinationAlpha || f == GpuBlendFactor::OneMinusDestinationAlpha;
}

/** Works out the weights a constant fragment blends with, the way blend_pixel would per pixel. */
void prepare_blend(DrawContext &ctx) {
    const GpuBlend &b = ctx.pipeline->blend;
    Color src = ctx.fragment;
    src.r = std::clamp(src.r, 0.0f, 1.0f);
    src.g = std::clamp(src.g, 0.0f, 1.0f);
    src.b = std::clamp(src.b, 0.0f, 1.0f);
    src.a = std::clamp(src.a, 0.0f, 1.0f);
    const float constant = std::clamp(b.constant, 0.0f, 1.0f);
    const float fs = blend_factor(b.source, src, {}, constant);
    ctx.dest_weight = blend_factor(b.destination, src, {}, constant);
    ctx.source_term = {src.r * fs, src.g * fs, src.b * fs};
    ctx.alpha_bits = to_byte(src.a) << kAlphaShiftBits;
}

/** Works out once what a triangle of one value shades to, so its pixels skip the interpolation, the
 *  texture sampling and the blend math that only depend on that value. */
void prepare_fragment(DrawContext &ctx) {
    const Triangle &t = ctx.tri;
    ctx.limits = limits_of(ctx.pipeline->sampler);
    ctx.inv_area = 1.0f / ctx.area;
    ctx.constant = same_attributes(t[0], t[1]) && same_attributes(t[0], t[2]);
    ctx.visible = false;
    ctx.replaces = false;
    ctx.fragment = {};
    if (!ctx.constant) {
        return;
    }
    Attributes raw{};
    for (size_t k = 0; k < kAttributeCount; ++k) {
        raw[k] = t[0].attr[k] / t[0].inv_w;
    }
    ctx.visible = shade(*ctx.pipeline, ctx.texture, ctx.limits, raw, ctx.fragment);
    const GpuPipeline &p = *ctx.pipeline;
    if (p.blend.enabled) {
        ctx.fragment.r *= p.blend.source_scale;
        ctx.fragment.g *= p.blend.source_scale;
        ctx.fragment.b *= p.blend.source_scale;
    }
    const GpuColorMask &m = p.mask;
    ctx.replaces = !p.blend.enabled && m.r && m.g && m.b && m.a;
    if (ctx.replaces) {
        ctx.packed = pack(blend_pixel(p.blend, ctx.fragment, {}));
    }
    ctx.blends_fast = p.blend.enabled && ctx.visible && !depends_on_pixel(p.blend.source) &&
                      !depends_on_pixel(p.blend.destination);
    if (ctx.blends_fast) {
        prepare_blend(ctx);
    }
}

/** Rasterizes one triangle at pixel centers with the top left rule. */
void rasterize(DrawContext &ctx) {
    Triangle &t = ctx.tri;
    ctx.area = edge(t[0], t[1], t[2].x, t[2].y);
    if (ctx.area == 0.0f) {
        return;
    }
    if (ctx.area < 0.0f) {
        std::swap(t[1], t[2]);
        ctx.area = -ctx.area;
    }
    prepare_fragment(ctx);
    const bool own0 = top_left(t[1], t[2]), own1 = top_left(t[2], t[0]),
               own2 = top_left(t[0], t[1]);
    const PixelRange r = bounds(t, ctx.color->size, ctx.pipeline->scissor);
    for (int y = r.y0; y < r.y1; ++y) {
        for (int x = r.x0; x < r.x1; ++x) {
            const float px = float(x) + kHalf, py = float(y) + kHalf;
            const float e0 = edge(t[1], t[2], px, py), e1 = edge(t[2], t[0], px, py),
                        e2 = edge(t[0], t[1], px, py);
            if (covers(e0, own0) && covers(e1, own1) && covers(e2, own2)) {
                write_pixel(ctx, x, y, {e0 * ctx.inv_area, e1 * ctx.inv_area, e2 * ctx.inv_area});
            }
        }
    }
}

/** Places one vertex in target pixels for its space and divides the attributes by w. */
bool place(GpuSpace space, const GpuVertex &v, Size size, RasterVertex &out) {
    float w = 1.0f;
    out.x = v.x;
    out.y = v.y;
    out.depth = v.z;
    if (space == GpuSpace::Clip) {
        if (!(v.w > 0.0f)) {
            return false;
        }
        w = v.w;
        out.x = (v.x / w * kHalf + kHalf) * float(size.w);
        out.y = (kHalf - v.y / w * kHalf) * float(size.h);
        out.depth = kHalf - v.z / w * kHalf;
    }
    out.inv_w = 1.0f / w;
    const Attributes raw{v.s, v.t, v.q, v.r, v.g, v.b, v.a, v.fog};
    for (size_t k = 0; k < kAttributeCount; ++k) {
        out.attr[k] = raw[k] * out.inv_w;
    }
    return true;
}

/** Rasterizes every triangle of one draw, skipping a triangle a vertex of which is behind the eye.
 */
void rasterize_draw(DrawContext &ctx, const GpuDraw &draw, const std::vector<GpuVertex> &vertices) {
    for (uint32_t i = 0; i < draw.vertex_count; i += uint32_t(kCorners)) {
        bool whole = true;
        for (uint32_t k = 0; k < kCorners; ++k) {
            whole = place(draw.pipeline.space, vertices[draw.first_vertex + i + k], ctx.color->size,
                          ctx.tri[k]) &&
                    whole;
        }
        if (whole) {
            rasterize(ctx);
        }
    }
}

/** Words the error of a target name nobody created. */
std::string unknown_target(GpuTarget target) {
    return "Unknown target " + std::to_string(target);
}

/** Fails fast when a rectangle leaves its surface. */
void require_inside(Rect r, Size size, const char *what) {
    if (r.x < 0 || r.y < 0 || r.w < 0 || r.h < 0 || r.x + r.w > size.w || r.y + r.h > size.h) {
        throw std::out_of_range(std::string(what) + " leaves its surface");
    }
}

/** Samples a target pixel for the display, bilinear or nearest, with clamped edges. */
Color display_sample(const SoftSurface &s, float fx, float fy, bool linear) {
    const auto at = [&](int x, int y) {
        const int cx = std::clamp(x, 0, s.size.w - 1), cy = std::clamp(y, 0, s.size.h - 1);
        return unpack(s.color[size_t(cy) * size_t(s.size.w) + size_t(cx)]);
    };
    if (!linear) {
        return at(int(std::floor(fx)), int(std::floor(fy)));
    }
    const float bx = fx - kHalf, by = fy - kHalf;
    const int x0 = int(std::floor(bx)), y0 = int(std::floor(by));
    const float ax = bx - float(x0), ay = by - float(y0);
    return mix(mix(at(x0, y0), at(x0 + 1, y0), ax), mix(at(x0, y0 + 1), at(x0 + 1, y0 + 1), ax),
               ay);
}
} // namespace

/** Reports the largest side the host can address. */
int SoftGpuDevice::max_size() const {
    return std::numeric_limits<int>::max();
}

/** Stores the canvas size and clears the canvas to black. */
void SoftGpuDevice::set_output(Size output) {
    if (output.w <= 0 || output.h <= 0) {
        throw std::invalid_argument("Output size is empty");
    }
    output_ = output;
    canvas_.assign(size_t(output.w) * size_t(output.h), kBlackPixel);
}

/** Finds a target. */
SoftSurface &SoftGpuDevice::surface(GpuTarget target) {
    const auto it = targets_.find(target);
    if (it == targets_.end()) {
        throw std::out_of_range(unknown_target(target));
    }
    return it->second;
}

/** Finds a texture. */
SoftTexture &SoftGpuDevice::texture(GpuTexture name) {
    const auto it = textures_.find(name);
    if (it == textures_.end()) {
        throw std::out_of_range("Unknown texture " + std::to_string(name));
    }
    return it->second;
}

/** Reads a target size. */
Size SoftGpuDevice::target_size(GpuTarget target) const {
    return known_target(target).size;
}

/** Reads the color plane of a target. */
std::span<const uint32_t> SoftGpuDevice::target_pixels(GpuTarget target) const {
    return known_target(target).color;
}

/** Reads the depth plane of a target. */
std::span<const float> SoftGpuDevice::target_depth(GpuTarget target) const {
    return known_target(target).depth;
}

/** Finds a target for a reader or fails fast. */
const SoftSurface &SoftGpuDevice::known_target(GpuTarget target) const {
    const auto it = targets_.find(target);
    if (it == targets_.end()) {
        throw std::out_of_range(unknown_target(target));
    }
    return it->second;
}

/** Allocates a cleared target of the named size. */
void SoftGpuDevice::create_target(const GpuCommand &c) {
    if (c.target == kNoGpuName || targets_.count(c.target) || c.size.w <= 0 || c.size.h <= 0) {
        throw std::invalid_argument("Bad target create");
    }
    SoftSurface s;
    s.size = c.size;
    const size_t count = size_t(c.size.w) * size_t(c.size.h);
    s.color.assign(count, 0);
    if (c.with_depth) {
        s.depth.assign(count, 0.0f);
    }
    targets_.emplace(c.target, std::move(s));
}

/** Reallocates a target at a new size and copies the rows both sizes share. */
void SoftGpuDevice::resize_target(const GpuCommand &c) {
    SoftSurface &old = surface(c.target);
    if (c.size.w <= 0 || c.size.h <= 0) {
        throw std::invalid_argument("Bad target resize");
    }
    SoftSurface s;
    s.size = c.size;
    const size_t count = size_t(c.size.w) * size_t(c.size.h);
    s.color.assign(count, 0);
    if (!old.depth.empty()) {
        s.depth.assign(count, 0.0f);
    }
    const int w = std::min(old.size.w, c.size.w), h = std::min(old.size.h, c.size.h);
    for (int y = 0; y < h; ++y) {
        const size_t from = size_t(y) * size_t(old.size.w), to = size_t(y) * size_t(c.size.w);
        std::copy_n(old.color.begin() + std::ptrdiff_t(from), w,
                    s.color.begin() + std::ptrdiff_t(to));
        if (!old.depth.empty()) {
            std::copy_n(old.depth.begin() + std::ptrdiff_t(from), w,
                        s.depth.begin() + std::ptrdiff_t(to));
        }
    }
    old = std::move(s);
}

/** Allocates the levels of a texture. */
void SoftGpuDevice::create_texture(const GpuCommand &c) {
    if (c.texture == kNoGpuName || textures_.count(c.texture) || c.size.w <= 0 || c.size.h <= 0 ||
        c.levels == 0) {
        throw std::invalid_argument("Bad texture create");
    }
    SoftTexture t;
    t.size = c.size;
    for (uint32_t level = 0; level < c.levels; ++level) {
        const Size s = level_size(c.size, level);
        t.levels.emplace_back(size_t(s.w) * size_t(s.h), 0u);
    }
    textures_.emplace(c.texture, std::move(t));
}

/** Writes a rectangle of texels into one level. */
void SoftGpuDevice::upload_texture(const GpuCommand &c) {
    SoftTexture &t = texture(c.texture);
    if (c.level >= t.levels.size()) {
        throw std::out_of_range("Texture level is missing");
    }
    const Size s = level_size(t.size, c.level);
    require_inside(c.rect, s, "Texture upload");
    if (c.texels.size() != size_t(c.rect.w) * size_t(c.rect.h)) {
        throw std::invalid_argument("Texture upload has the wrong texel count");
    }
    for (int y = 0; y < c.rect.h; ++y) {
        const size_t to = size_t(c.rect.y + y) * size_t(s.w) + size_t(c.rect.x);
        std::copy_n(c.texels.begin() + std::ptrdiff_t(size_t(y) * size_t(c.rect.w)), c.rect.w,
                    t.levels[c.level].begin() + std::ptrdiff_t(to));
    }
}

/** Resizes guest pixels with nearest sampling into a rectangle of a target. */
void SoftGpuDevice::upload_target(const GpuCommand &c) {
    SoftSurface &s = surface(c.target);
    require_inside(c.rect, s.size, "Target upload");
    const Size grid = c.size.w > 0 && c.size.h > 0 ? c.size : Size{c.rect.w, c.rect.h};
    if (c.texels.size() != size_t(grid.w) * size_t(grid.h)) {
        throw std::invalid_argument("Target upload has the wrong texel count");
    }
    for (int y = 0; y < c.rect.h; ++y) {
        const int sy = int(int64_t(y) * grid.h / c.rect.h);
        for (int x = 0; x < c.rect.w; ++x) {
            const int sx = int(int64_t(x) * grid.w / c.rect.w);
            s.color[size_t(c.rect.y + y) * size_t(s.size.w) + size_t(c.rect.x + x)] =
                c.texels[size_t(sy) * size_t(grid.w) + size_t(sx)];
        }
    }
}

/** Copies a target region into level zero of a texture. */
void SoftGpuDevice::copy_to_texture(const GpuCommand &c) {
    const SoftSurface &s = surface(c.target);
    SoftTexture &t = texture(c.texture);
    require_inside(c.rect, s.size, "Target copy");
    require_inside({0, 0, c.rect.w, c.rect.h}, t.size, "Texture copy");
    for (int y = 0; y < c.rect.h; ++y) {
        const size_t from = size_t(c.rect.y + y) * size_t(s.size.w) + size_t(c.rect.x);
        std::copy_n(s.color.begin() + std::ptrdiff_t(from), c.rect.w,
                    t.levels[0].begin() + std::ptrdiff_t(size_t(y) * size_t(t.size.w)));
    }
}

/** Fills the waiting readback and wakes the thread that asked. */
void SoftGpuDevice::read_back(const GpuCommand &c) {
    const SoftSurface &s = surface(c.target);
    require_inside(c.rect, s.size, "Readback");
    if (!c.readback) {
        throw std::invalid_argument("Readback has no destination");
    }
    std::vector<uint32_t> pixels(size_t(c.rect.w) * size_t(c.rect.h));
    for (int y = 0; y < c.rect.h; ++y) {
        const size_t from = size_t(c.rect.y + y) * size_t(s.size.w) + size_t(c.rect.x);
        std::copy_n(s.color.begin() + std::ptrdiff_t(from), c.rect.w,
                    pixels.begin() + std::ptrdiff_t(size_t(y) * size_t(c.rect.w)));
    }
    const std::lock_guard guard(c.readback->lock);
    c.readback->pixels = std::move(pixels);
    c.readback->done = true;
    c.readback->ready.notify_all();
}

/** Runs the clears and then every draw of the pass in order. */
void SoftGpuDevice::run_pass(const GpuCommand &c, const std::vector<GpuVertex> &vertices) {
    const GpuPass &pass = c.pass;
    SoftSurface &color = surface(pass.color);
    SoftSurface *depth = pass.depth != kNoGpuName ? &surface(pass.depth) : nullptr;
    if (depth &&
        (depth->depth.empty() || depth->size.w != color.size.w || depth->size.h != color.size.h)) {
        throw std::invalid_argument("Depth target does not match the color target");
    }
    clear_pass(pass, color, depth);
    for (const auto &draw : pass.draws) {
        if (size_t(draw.first_vertex) + draw.vertex_count > vertices.size() ||
            draw.vertex_count % kCorners != 0) {
            throw std::out_of_range("Draw leaves the vertices of its list");
        }
        const GpuDepth &d = draw.pipeline.depth;
        if ((d.test || d.write) && !depth) {
            throw std::invalid_argument("Depth draw has no depth target");
        }
        DrawContext ctx{};
        ctx.color = &color;
        ctx.depth = depth;
        ctx.pipeline = &draw.pipeline;
        if (draw.pipeline.textured) {
            ctx.texture = &texture(draw.pipeline.sampler.texture);
        }
        rasterize_draw(ctx, draw, vertices);
    }
}

/** Fills the color and depth planes with the clear values a pass asks for. */
void SoftGpuDevice::clear_pass(const GpuPass &pass, SoftSurface &color, SoftSurface *depth) {
    if (pass.clear_color) {
        std::fill(color.color.begin(), color.color.end(), *pass.clear_color);
    }
    if (pass.clear_depth && depth) {
        std::fill(depth->depth.begin(), depth->depth.end(), *pass.clear_depth);
    }
}

/** Runs each command of the list in order. */
void SoftGpuDevice::replay(GpuCommandList &list) {
    for (const auto &c : list.commands) {
        switch (c.kind) {
        case GpuCommand::Kind::CreateTarget:
            create_target(c);
            break;
        case GpuCommand::Kind::ResizeTarget:
            resize_target(c);
            break;
        case GpuCommand::Kind::DestroyTarget:
            surface(c.target);
            targets_.erase(c.target);
            break;
        case GpuCommand::Kind::CreateTexture:
            create_texture(c);
            break;
        case GpuCommand::Kind::DestroyTexture:
            texture(c.texture);
            textures_.erase(c.texture);
            break;
        case GpuCommand::Kind::UploadTexture:
            upload_texture(c);
            break;
        case GpuCommand::Kind::UploadTarget:
            upload_target(c);
            break;
        case GpuCommand::Kind::CopyTargetToTexture:
            copy_to_texture(c);
            break;
        case GpuCommand::Kind::Pass:
            run_pass(c, list.vertices);
            break;
        case GpuCommand::Kind::Readback:
            read_back(c);
            break;
        }
    }
}

namespace {
/** Picks the field a source row belongs to: the shown target on its parity, the other field else.
 */
const SoftSurface &field_for_row(const SoftSurface *shown, const SoftSurface *other, int row,
                                 int parity) {
    return other && ((row & 1) != (parity & 1)) ? *other : *shown;
}

/** Writes one output pixel of the displayed picture with brightness applied. */
uint32_t shown_pixel(const Color &c, uint8_t brightness) {
    const float gain = float(brightness) / kChannelMaxFloat;
    return pack({c.r * gain, c.g * gain, c.b * gain, 1.0f});
}
} // namespace

/** Composes the display into the canvas, then the overlay over the placed area. */
void SoftGpuDevice::show(const GpuDisplay &display, Rect dest, Presentation placement,
                         const OverlayFrame *overlay) {
    if (output_.w <= 0 || output_.h <= 0) {
        throw std::logic_error("The soft device has no output size");
    }
    std::fill(canvas_.begin(), canvas_.end(), kBlackPixel);
    if (display.target != kNoGpuName) {
        draw_display(display, dest, placement);
    }
    if (overlay && !overlay->empty() && dest.w > 0 && dest.h > 0) {
        compose_overlay(*overlay, dest);
    }
    ++shows_;
}

/** Samples the display target into the placed area of the canvas. */
void SoftGpuDevice::draw_display(const GpuDisplay &display, Rect dest,
                                 const Presentation &placement) {
    const SoftSurface &shown = surface(display.target);
    const SoftSurface *other =
        display.other_field != kNoGpuName ? &surface(display.other_field) : nullptr;
    require_inside(display.source, shown.size, "Display source");
    if (dest.w == display.source.w && dest.h == display.source.h &&
        placement.brightness == kChannelMax && dest.x >= 0 && dest.y >= 0 &&
        dest.x + dest.w <= output_.w && dest.y + dest.h <= output_.h) {
        // One to one at full brightness: every sample falls on a texel center, so a row is a copy.
        for (int row = 0; row < dest.h; ++row) {
            const SoftSurface &field =
                field_for_row(&shown, other, display.source.y + row, display.parity);
            const uint32_t *from = field.color.data() +
                                   size_t(display.source.y + row) * size_t(field.size.w) +
                                   size_t(display.source.x);
            uint32_t *to =
                canvas_.data() + size_t(dest.y + row) * size_t(output_.w) + size_t(dest.x);
            for (int col = 0; col < dest.w; ++col) {
                to[col] = from[col] | kOpaqueAlphaMask;
            }
        }
        return;
    }
    for (int y = std::max(0, dest.y); y < std::min(output_.h, dest.y + dest.h); ++y) {
        const float fy = float(display.source.y) +
                         (float(y - dest.y) + kHalf) * float(display.source.h) / float(dest.h);
        const SoftSurface &field =
            field_for_row(&shown, other, int(std::floor(fy)), display.parity);
        for (int x = std::max(0, dest.x); x < std::min(output_.w, dest.x + dest.w); ++x) {
            const float fx = float(display.source.x) +
                             (float(x - dest.x) + kHalf) * float(display.source.w) / float(dest.w);
            canvas_[size_t(y) * size_t(output_.w) + size_t(x)] =
                shown_pixel(display_sample(field, fx, fy, placement.linear), placement.brightness);
        }
    }
}

/** Draws the overlay quads into the placed area of the canvas. */
void SoftGpuDevice::compose_overlay(const OverlayFrame &frame, Rect dest) {
    const Rect clip{std::max(0, dest.x), std::max(0, dest.y),
                    std::min(output_.w, dest.x + dest.w) - std::max(0, dest.x),
                    std::min(output_.h, dest.y + dest.h) - std::max(0, dest.y)};
    if (clip.w <= 0 || clip.h <= 0) {
        return;
    }
    std::vector<uint32_t> area(size_t(clip.w) * size_t(clip.h));
    for (int y = 0; y < clip.h; ++y) {
        std::copy_n(canvas_.begin() +
                        std::ptrdiff_t(size_t(clip.y + y) * size_t(output_.w) + size_t(clip.x)),
                    clip.w, area.begin() + std::ptrdiff_t(size_t(y) * size_t(clip.w)));
    }
    SoftCanvas canvas;
    canvas.bind(area.data(), {clip.w, clip.h});
    canvas.draw_overlay(frame);
    for (int y = 0; y < clip.h; ++y) {
        std::copy_n(area.begin() + std::ptrdiff_t(size_t(y) * size_t(clip.w)), clip.w,
                    canvas_.begin() +
                        std::ptrdiff_t(size_t(clip.y + y) * size_t(output_.w) + size_t(clip.x)));
    }
}
} // namespace dfs::sys
