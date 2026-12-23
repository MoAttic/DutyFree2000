// SPDX-License-Identifier: GPL-3.0-or-later
// The pure tables of the GS GPU bridge: how the GS registers map to blend, compare, size and
// pipeline values, and how a primitive becomes triangles. Nothing here touches the recorder.
#include "r_gs_gpu_bridge.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace dfs::renderer {
namespace {
using sys::GpuBlend;
using sys::GpuBlendEquation;
using sys::GpuBlendFactor;
using sys::GpuCompare;

/** The values of the A, B and D terms of ALPHA. */
constexpr int kTermSource = 0, kTermDestination = 1, kTermZero = 2;
/** The values of the C term of ALPHA. */
constexpr int kFactorSourceAlpha = 0, kFactorDestinationAlpha = 1, kFactorFixed = 2;
/** The number of values a blend term takes, which packs a term triple into one index. */
constexpr int kTerms = 3;
/** The corners of a triangle. */
constexpr int kTriangleCorners = 3;
/** The ZTST mode that passes a fragment strictly nearer. */
constexpr int kZtstGreater = 3;
/** The largest depth value of the 32, 24 and 16 bit depth formats. */
constexpr uint32_t kDepthMax32 = 0xFFFFFFFFu, kDepthMax24 = 0xFFFFFFu, kDepthMax16 = 0xFFFFu;

/** Packs the terms A, B and D into one code, base three. */
constexpr int term_code(int a, int b, int d) {
    return (a * kTerms + b) * kTerms + d;
}
/** The most an alpha test fail mode can name, and the modes in order. */
constexpr int kAfailKeep = 0, kAfailFrameOnly = 1, kAfailDepthOnly = 2, kAfailRgbOnly = 3;
/** The TEX1 minification filters that blend between mip levels. */
constexpr int kMinNearestMipLinear = 3, kMinLinearMipLinear = 5;
/** The ALPHA FIX register holds a byte over this. */
constexpr float kFixUnit = 128.0f;
/** The largest values of the GS texture function and wrap mode registers. */
constexpr int kTexFunctionMax = 3, kWrapMax = 3;
/** The channel widths and masks of a 16 bit pixel, the green and blue shifts and the alpha bit. */
constexpr uint32_t kFiveBits = 0x1Fu, kGreenShift16 = 5u, kBlueShift16 = 10u, kAlphaBit16 = 0x8000u;
/** One byte of the frame mask. */
constexpr uint32_t kByteMask = 0xFFu;
/** The bit offsets of the channels of a 32 bit pixel. */
constexpr uint32_t kGreenShift = 8u, kBlueShift = 16u, kAlphaShift = 24u;

/** Builds one blend row from an equation and the two factors. */
GpuBlend row(GpuBlendEquation equation, GpuBlendFactor source, GpuBlendFactor destination,
             float constant) {
    GpuBlend blend;
    blend.enabled = true;
    blend.equation = equation;
    blend.source = source;
    blend.destination = destination;
    blend.constant = constant;
    return blend;
}

/** Maps the C term to the factor, or to one minus the factor. */
GpuBlendFactor factor_of(int c, bool inverse) {
    switch (c) {
    case kFactorSourceAlpha:
        return inverse ? GpuBlendFactor::OneMinusSourceAlpha : GpuBlendFactor::SourceAlpha;
    case kFactorDestinationAlpha:
        return inverse ? GpuBlendFactor::OneMinusDestinationAlpha
                       : GpuBlendFactor::DestinationAlpha;
    case kFactorFixed:
        return inverse ? GpuBlendFactor::OneMinusConstant : GpuBlendFactor::Constant;
    default:
        throw std::invalid_argument("ALPHA C names a reserved value");
    }
}

/** Handles A equal to B, where the formula leaves D alone. */
GpuBlend d_alone(int d) {
    switch (d) {
    case kTermSource:
        return {};
    case kTermDestination:
        return row(GpuBlendEquation::Add, GpuBlendFactor::Zero, GpuBlendFactor::One, 0);
    default:
        return row(GpuBlendEquation::Add, GpuBlendFactor::Zero, GpuBlendFactor::Zero, 0);
    }
}

/** Folds one plus C into the source scale for the two rows that add the source twice. */
std::optional<GpuBlend> double_source(int b, int c, int fix) {
    if (c != kFactorFixed) {
        return std::nullopt;
    }
    const float constant = float(fix) / kFixUnit;
    const bool keeps_destination = b == kTermDestination;
    GpuBlend blend = row(
        keeps_destination ? GpuBlendEquation::Subtract : GpuBlendEquation::Add, GpuBlendFactor::One,
        keeps_destination ? GpuBlendFactor::Constant : GpuBlendFactor::Zero, constant);
    blend.source_scale = 1.0f + constant;
    return blend;
}

/** The rows of the table for A, B and D that differ, packed as a, b, d in base three. */
std::optional<GpuBlend> table_row(int a, int b, int d, int c, float constant) {
    const GpuBlendFactor f = factor_of(c, false), n = factor_of(c, true);
    using E = GpuBlendEquation;
    using F = GpuBlendFactor;
    constexpr int S = kTermSource, D = kTermDestination, Z = kTermZero;
    switch (term_code(a, b, d)) {
    case term_code(S, D, D):
        return row(E::Add, f, n, constant);
    case term_code(S, Z, D):
        return row(E::Add, f, F::One, constant);
    case term_code(Z, D, D):
        return row(E::Add, F::Zero, n, constant);
    case term_code(S, D, Z):
        return row(E::Subtract, f, f, constant);
    case term_code(D, S, Z):
        return row(E::ReverseSubtract, f, f, constant);
    case term_code(Z, S, D):
        return row(E::ReverseSubtract, f, F::One, constant);
    case term_code(Z, D, S):
        return row(E::Subtract, F::One, f, constant);
    case term_code(D, Z, S):
        return row(E::Add, F::One, f, constant);
    case term_code(D, S, S):
        return row(E::Add, n, f, constant);
    case term_code(Z, S, S):
        return row(E::Add, n, F::Zero, constant);
    case term_code(D, Z, Z):
        return row(E::Add, F::Zero, f, constant);
    case term_code(S, Z, Z):
        return row(E::Add, f, F::Zero, constant);
    case term_code(Z, S, Z):
    case term_code(Z, D, Z):
        return row(E::Add, F::Zero, F::Zero, 0);
    default:
        return std::nullopt;
    }
}

/** Reads a mask of a 32 bit pixel into the channels it protects. Reports a partial byte. */
bool byte_protects(uint32_t mask, uint32_t shift, bool &partial) {
    const uint32_t value = (mask >> shift) & kByteMask;
    partial = partial || (value != 0 && value != kByteMask);
    return value == kByteMask;
}

/** Reads a mask of a 16 bit pixel field. Reports a partial field. */
bool field_protects(uint32_t mask, uint32_t shift, uint32_t full, bool &partial) {
    const uint32_t value = (mask >> shift) & full;
    partial = partial || (value != 0 && value != full);
    return value == full;
}

/** Turns FBMASK into channel write flags, and flags a mask that is not whole channels. */
sys::GpuColorMask mask_of(const GsTarget &target, bridge::Unsupported &lost) {
    sys::GpuColorMask mask;
    bool partial = false;
    if (bridge::storage_of(target.fpsm) == bridge::Storage::Full) {
        mask.r = !byte_protects(target.fbmask, 0, partial);
        mask.g = !byte_protects(target.fbmask, kGreenShift, partial);
        mask.b = !byte_protects(target.fbmask, kBlueShift, partial);
        mask.a = !byte_protects(target.fbmask, kAlphaShift, partial);
    } else {
        mask.r = !field_protects(target.fbmask, 0, kFiveBits, partial);
        mask.g = !field_protects(target.fbmask, kGreenShift16, kFiveBits, partial);
        mask.b = !field_protects(target.fbmask, kBlueShift16, kFiveBits, partial);
        mask.a = (target.fbmask & kAlphaBit16) == 0;
    }
    if (partial) {
        lost.mask = true;
        return {};
    }
    return mask;
}

/** The compare that passes exactly the fragments the given one fails. */
GpuCompare opposite(GpuCompare compare) {
    switch (compare) {
    case GpuCompare::Never:
        return GpuCompare::Always;
    case GpuCompare::Always:
        return GpuCompare::Never;
    case GpuCompare::Less:
        return GpuCompare::GreaterEqual;
    case GpuCompare::LessEqual:
        return GpuCompare::Greater;
    case GpuCompare::Equal:
        return GpuCompare::NotEqual;
    case GpuCompare::GreaterEqual:
        return GpuCompare::Less;
    case GpuCompare::Greater:
        return GpuCompare::LessEqual;
    case GpuCompare::NotEqual:
        return GpuCompare::Equal;
    }
    throw std::invalid_argument("Compare names no mode");
}

/** Builds the pipeline of the fragments that fail the alpha test, by the fail mode. */
sys::GpuPipeline failing_pipeline(const sys::GpuPipeline &main, int afail) {
    sys::GpuPipeline failing = main;
    failing.alpha_test.compare = opposite(main.alpha_test.compare);
    if (afail == kAfailFrameOnly || afail == kAfailRgbOnly) {
        failing.depth.write = false;
    }
    if (afail == kAfailDepthOnly) {
        failing.mask = {false, false, false, false};
    }
    if (afail == kAfailRgbOnly) {
        failing.mask.a = false;
    }
    return failing;
}

/** Turns the packed FOGCOL bytes into a fog color in vertex units. */
void fog_color(uint32_t fogcol, float (&out)[sys::kFogChannels]) {
    out[0] = bridge::unit_of(float(fogcol & kByteMask));
    out[1] = bridge::unit_of(float((fogcol >> kGreenShift) & kByteMask));
    out[2] = bridge::unit_of(float((fogcol >> kBlueShift) & kByteMask));
}

/** Checks the vertex count of a primitive against its kind. */
int expected_vertices(GsPrimitive kind) {
    switch (kind) {
    case GsPrimitive::Point:
        return 1;
    case GsPrimitive::Line:
    case GsPrimitive::Sprite:
        return 2;
    case GsPrimitive::Triangle:
        return kTriangleCorners;
    }
    throw std::invalid_argument("Primitive names no kind");
}

/** One corner of a triangle before it is placed. */
struct Corner {
    float x, y;
    const GsVertex *shape;  /**< Gives z, fog and the colors the corner shades with. */
    const GsVertex *coords; /**< Gives the texture coordinates of the corner. */
};

/** Builds the device vertex of a corner at a scale. */
sys::GpuVertex place(const GsDraw &draw, const Corner &corner, float scale, float depth_scale,
                     const GsVertex &color) {
    sys::GpuVertex out{};
    out.x = corner.x * scale;
    out.y = corner.y * scale;
    out.z = float(corner.shape->z) / depth_scale;
    out.w = 1.0f;
    const GsVertex &uv = *corner.coords;
    if (draw.texture.enabled && uv.uv) {
        out.s = uv.s / float(draw.texture.width);
        out.t = uv.t / float(draw.texture.height);
        out.q = 1.0f;
    } else {
        out.s = uv.s;
        out.t = uv.t;
        out.q = uv.q;
    }
    out.r = bridge::unit_of(color.r);
    out.g = bridge::unit_of(color.g);
    out.b = bridge::unit_of(color.b);
    out.a = bridge::unit_of(color.a);
    out.fog = corner.shape->f;
    return out;
}

/** Appends the two triangles of a quad given by four corners in order top left, top right, bottom
 *  left, bottom right. */
void push_quad(std::vector<sys::GpuVertex> &out, const sys::GpuVertex &tl, const sys::GpuVertex &tr,
               const sys::GpuVertex &bl, const sys::GpuVertex &br) {
    out.insert(out.end(), {tl, tr, bl, tr, br, bl});
}

/** Appends a sprite: two triangles that take color, depth and fog from the second vertex. */
void append_sprite(const GsDraw &draw, float scale, float depth_scale,
                   std::vector<sys::GpuVertex> &out) {
    const GsVertex &a = draw.vertices[0], &b = draw.vertices[1];
    const GsVertex &shade = b;
    auto at = [&](float x, float y, const GsVertex *across, const GsVertex *down) {
        Corner corner{x, y, &shade, across};
        sys::GpuVertex v = place(draw, corner, scale, depth_scale, shade);
        const GsVertex &vertical = *down;
        if (draw.texture.enabled && vertical.uv) {
            v.t = vertical.t / float(draw.texture.height);
        } else {
            v.t = vertical.t;
        }
        return v;
    };
    push_quad(out, at(a.x, a.y, &a, &a), at(b.x, a.y, &b, &a), at(a.x, b.y, &a, &b),
              at(b.x, b.y, &b, &b));
}

/** Appends one gouraud or flat triangle. */
void append_triangle(const GsDraw &draw, float scale, float depth_scale,
                     std::vector<sys::GpuVertex> &out) {
    const GsVertex &flat = draw.vertices[2];
    for (int i = 0; i < kTriangleCorners; ++i) {
        const GsVertex &v = draw.vertices[i];
        const Corner corner{v.x, v.y, &v, &v};
        out.push_back(place(draw, corner, scale, depth_scale, draw.gouraud ? v : flat));
    }
}

/** Appends the quad along a segment, one target pixel wide at least, or around a point. */
void append_stroke(const GsDraw &draw, float scale, float depth_scale,
                   std::vector<sys::GpuVertex> &out) {
    const GsVertex &first = draw.vertices[0];
    const GsVertex &last = draw.vertices[draw.vertex_count - 1];
    // Half the width of the stroke in GS pixels, which is never under half a target pixel.
    const float half = std::max(scale, 1.0f) * 0.5f / scale;
    const float x0 = std::floor(first.x) + 0.5f, y0 = std::floor(first.y) + 0.5f;
    const float x1 = std::floor(last.x) + 0.5f, y1 = std::floor(last.y) + 0.5f;
    const float dx = x1 - x0, dy = y1 - y0;
    const float length = std::sqrt(dx * dx + dy * dy);
    // A point has no direction, so it takes the horizontal one and grows by half on both ends.
    const float ux = length > 0 ? dx / length : 1.0f, uy = length > 0 ? dy / length : 0.0f;
    const float grow = length > 0 ? 0.0f : half;
    const float nx = -uy * half, ny = ux * half;
    auto at = [&](float x, float y, const GsVertex &end) {
        const Corner corner{x, y, &end, &end};
        return place(draw, corner, scale, depth_scale, draw.gouraud ? end : last);
    };
    const float ax = x0 - ux * grow, ay = y0 - uy * grow, bx = x1 + ux * grow, by = y1 + uy * grow;
    push_quad(out, at(ax - nx, ay - ny, first), at(bx - nx, by - ny, last),
              at(ax + nx, ay + ny, first), at(bx + nx, by + ny, last));
}
} // namespace

namespace bridge {
/** Names the storage class of a color format. */
Storage storage_of(int psm) {
    switch (psm) {
    case kPsmCt32:
    case kPsmCt24:
        return Storage::Full;
    case kPsmCt16:
    case kPsmCt16S:
        return Storage::Half;
    default:
        throw std::invalid_argument("A frame buffer names a format that is no color format");
    }
}

/** Reads how many blocks a pixel row takes. */
uint32_t row_blocks(Storage storage, uint32_t width) {
    return storage == Storage::Full ? width : std::max(1u, width / 2u);
}

/** Reads the depth range of a ZBUF format. */
uint32_t depth_max(int zpsm) {
    switch (zpsm) {
    case kPsmZ32:
        return kDepthMax32;
    case kPsmZ24:
        return kDepthMax24;
    case kPsmZ16:
    case kPsmZ16S:
        return kDepthMax16;
    default:
        throw std::invalid_argument("ZBUF names a format that is no depth format");
    }
}

/** Converts the inclusive scissor into target pixels, rounding outward. */
sys::Rect scissor_rect(const GsTarget &target, int percent) {
    if (target.sx1 < target.sx0 || target.sy1 < target.sy0) {
        return {0, 0, 0, 0};
    }
    const int x0 = target.sx0 * percent / kPercent, y0 = target.sy0 * percent / kPercent;
    const int x1 = ((target.sx1 + 1) * percent + kPercent - 1) / kPercent;
    const int y1 = ((target.sy1 + 1) * percent + kPercent - 1) / kPercent;
    return {x0, y0, x1 - x0, y1 - y0};
}

/** Folds the TEX0, TEX1 and CLAMP state of a draw into a sampler. */
sys::GpuSampler make_sampler(const GsTexture &texture, sys::GpuTexture name, float uv_scale) {
    if (texture.tfx < 0 || texture.tfx > kTexFunctionMax || texture.wms < 0 ||
        texture.wms > kWrapMax || texture.wmt < 0 || texture.wmt > kWrapMax) {
        throw std::invalid_argument("A texture names a reserved function or wrap mode");
    }
    sys::GpuSampler sampler;
    sampler.texture = name;
    sampler.linear = texture.mag_linear;
    sampler.mip_linear = texture.max_level > 0 && (texture.min_filter == kMinNearestMipLinear ||
                                                   texture.min_filter == kMinLinearMipLinear);
    sampler.wrap_u = static_cast<sys::GpuWrap>(texture.wms);
    sampler.wrap_v = static_cast<sys::GpuWrap>(texture.wmt);
    sampler.min_u = texture.minu;
    sampler.max_u = texture.maxu;
    sampler.min_v = texture.minv;
    sampler.max_v = texture.maxv;
    sampler.function = static_cast<sys::GpuTexFunction>(texture.tfx);
    sampler.alpha_from_texture = texture.tcc;
    sampler.lod_bias = texture.lod_bias;
    sampler.uv_scale = uv_scale;
    return sampler;
}

/** Turns FBMASK into the channels a draw writes. */
sys::GpuColorMask color_mask(const GsTarget &target, Unsupported &lost) {
    return mask_of(target, lost);
}

/** Reads a guest byte as a vertex unit. */
float unit_of(float byte) {
    return byte / kUnitByte;
}

/** Packs a flat color, clamped to a byte per channel. */
uint32_t pack_color(const GsVertex &v) {
    auto byte = [](float value) {
        return uint32_t(std::lround(std::clamp(value, 0.0f, kMaxByte)));
    };
    return byte(v.r) | byte(v.g) << kGreenShift | byte(v.b) << kBlueShift |
           byte(v.a) << kAlphaShift;
}

/** Plans the pipelines of one draw. */
PipelinePlan plan_pipeline(const GsDraw &draw, sys::Rect scissor, const sys::GpuSampler *sampler,
                           Unsupported &lost) {
    const GsPixelState &state = draw.state;
    PipelinePlan plan;
    sys::GpuPipeline &p = plan.main;
    p.space = sys::GpuSpace::Target;
    p.scissor = scissor;
    if (const auto blend = gs_blend(state)) {
        p.blend = *blend;
    } else {
        lost.blend = true;
    }
    lost.pabe = state.abe && state.pabe;
    lost.date = state.date;
    lost.colclamp = !state.colclamp;
    if (state.ate && gs_alpha_compare(state.atst) != GpuCompare::Always) {
        p.alpha_test = {true, gs_alpha_compare(state.atst), float(state.aref) / kFixUnit};
    }
    p.depth = {state.zte, state.zte ? gs_depth_compare(state.ztst) : GpuCompare::Always,
               !draw.target.zmsk};
    p.mask = color_mask(draw.target, lost);
    p.textured = sampler != nullptr;
    if (sampler) {
        p.sampler = *sampler;
    }
    p.fog = state.fge;
    fog_color(state.fogcol, p.fog_color);
    p.force_alpha_bit = state.fba;
    if (p.alpha_test.enabled && state.afail != kAfailKeep) {
        if (state.afail < kAfailKeep || state.afail > kAfailRgbOnly) {
            throw std::invalid_argument("TEST AFAIL names a reserved mode");
        }
        plan.failing = failing_pipeline(p, state.afail);
    }
    return plan;
}

/** Appends the triangles of a primitive. */
void append_vertices(const GsDraw &draw, int percent, std::vector<sys::GpuVertex> &out) {
    if (draw.vertex_count != expected_vertices(draw.kind)) {
        throw std::invalid_argument("A primitive carries the wrong number of vertices");
    }
    const float scale = float(percent) / float(kPercent);
    const float depth_scale = float(depth_max(draw.target.zpsm));
    switch (draw.kind) {
    case GsPrimitive::Sprite:
        append_sprite(draw, scale, depth_scale, out);
        break;
    case GsPrimitive::Triangle:
        append_triangle(draw, scale, depth_scale, out);
        break;
    case GsPrimitive::Point:
    case GsPrimitive::Line:
        append_stroke(draw, scale, depth_scale, out);
        break;
    }
}
} // namespace bridge

/** Folds ALPHA into a blend. */
std::optional<sys::GpuBlend> gs_blend(const GsPixelState &state) {
    if (!state.abe) {
        return GpuBlend{};
    }
    for (int term : {state.ab_a, state.ab_b, state.ab_d}) {
        if (term < kTermSource || term > kTermZero) {
            throw std::invalid_argument("ALPHA A, B or D names a reserved value");
        }
    }
    const float constant = float(state.fix) / kFixUnit;
    (void)factor_of(state.ab_c, false);
    if (state.ab_a == state.ab_b) {
        return d_alone(state.ab_d);
    }
    const int code = (state.ab_a * kTerms + state.ab_b) * kTerms + state.ab_d;
    constexpr int kSourceDestinationSource = 3, kSourceZeroSource = 6;
    if (code == kSourceDestinationSource || code == kSourceZeroSource) {
        return double_source(state.ab_b, state.ab_c, state.fix);
    }
    return table_row(state.ab_a, state.ab_b, state.ab_d, state.ab_c, constant);
}

/** Reads the ATST mode, which lists the eight modes in the order of the compare enum. */
sys::GpuCompare gs_alpha_compare(int atst) {
    constexpr int kModes = 8;
    if (atst < 0 || atst >= kModes) {
        throw std::invalid_argument("TEST ATST names no mode");
    }
    return static_cast<GpuCompare>(atst);
}

/** Reads the ZTST mode: never, always, greater or equal, greater. */
sys::GpuCompare gs_depth_compare(int ztst) {
    switch (ztst) {
    case 0:
        return GpuCompare::Never;
    case 1:
        return GpuCompare::Always;
    case 2:
        return GpuCompare::GreaterEqual;
    case kZtstGreater:
        return GpuCompare::Greater;
    default:
        throw std::invalid_argument("TEST ZTST names no mode");
    }
}

/** Sizes a target for a scale percent. */
sys::Size gs_target_size(uint32_t fbw, int rows, int scale_percent) {
    if (scale_percent <= 0) {
        throw std::invalid_argument("A scale percent is positive");
    }
    const int64_t width = int64_t(fbw) * bridge::kPixelsPerFbw * scale_percent / bridge::kPercent;
    const int64_t height = int64_t(rows) * scale_percent / bridge::kPercent;
    return {int(std::max<int64_t>(width, 1)), int(std::max<int64_t>(height, 1))};
}

/** Places a display rectangle in target pixels. */
sys::Rect display_source(const GsDisplay &display, int scale_percent) {
    auto scale = [&](int value) { return value * scale_percent / bridge::kPercent; };
    const int w = std::max(scale(display.width), display.width > 0 ? 1 : 0);
    const int h = std::max(scale(display.height), display.height > 0 ? 1 : 0);
    return {scale(display.x), scale(display.y), w, h};
}
} // namespace dfs::renderer
