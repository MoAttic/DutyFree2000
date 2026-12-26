// SPDX-License-Identifier: GPL-3.0-or-later
// The pure tables of the GS GPU bridge: how the GS registers map to blend, compare, size and
// pipeline values, and how a primitive becomes triangles. Nothing here touches the recorder.
#include "r_gs_gpu_bridge.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <iterator>
#include <limits>
#include <stdexcept>

namespace dfs::renderer {
namespace {
/** The values of the A, B and D terms of ALPHA. */
constexpr int kTermSource = 0, kTermDestination = 1, kTermZero = 2;
/** The values of the C term of ALPHA. */
constexpr int kFactorSourceAlpha = 0, kFactorDestinationAlpha = 1, kFactorFixed = 2;
/** The corners of a triangle. */
constexpr int kTriangleCorners = 3;
/** The ZTST mode that passes a fragment strictly nearer. */
constexpr int kZtstGreater = 3;
/** The largest depth value of the 32, 24 and 16 bit depth formats. */
constexpr uint32_t kDepthMax32 = 0xFFFFFFFFu, kDepthMax24 = 0xFFFFFFu, kDepthMax16 = 0xFFFFu;

/** The most an alpha test fail mode can name, and the modes in order. */
constexpr int kAfailKeep = 0, kAfailFrameOnly = 1, kAfailDepthOnly = 2, kAfailRgbOnly = 3;
/** The TEX1 minification filters that blend between mip levels. */
constexpr int kMinNearestMipLinear = 3, kMinLinearMipLinear = 5;
/** The ALPHA FIX register holds a byte over this. */
constexpr float kFixUnit = 128.0f;
/** The largest values of the GS texture function and wrap mode registers. */
constexpr int kTexFunctionMax = 3, kWrapMax = 3;
/** The channel mask of a 16 bit pixel and the shifts of its green, blue and alpha. */
constexpr uint32_t kFiveBits = 0x1Fu, kGreenShift16 = 5u, kBlueShift16 = 10u, kAlphaShift16 = 15u;
/** One byte of the frame mask. */
constexpr uint32_t kByteMask = 0xFFu;
/** The bit offsets of the channels of a 32 bit pixel. */
constexpr uint32_t kGreenShift = 8u, kBlueShift = 16u, kAlphaShift = 24u;

/** What weighs one side of a blend: nothing, all of it, the C term of ALPHA or one minus it. */
enum class Weight : uint8_t { None, All, Factor, Inverse };

/** One row of the ALPHA table: the A, B and D terms and the blend that gives (A - B) * C + D. */
struct AlphaRow {
    int a, b, d;
    MoTechGpuBlendEquation equation;
    Weight source, destination;
};

/** Every row with A and B apart that one blend can express. The two rows that add the source to
 *  itself are not here, since they need its scale. */
constexpr AlphaRow kAlphaRows[] = {
    {kTermSource, kTermDestination, kTermDestination, MOTECH_GPU_BLEND_ADD, Weight::Factor,
     Weight::Inverse},
    {kTermSource, kTermZero, kTermDestination, MOTECH_GPU_BLEND_ADD, Weight::Factor, Weight::All},
    {kTermZero, kTermDestination, kTermDestination, MOTECH_GPU_BLEND_ADD, Weight::None,
     Weight::Inverse},
    {kTermSource, kTermDestination, kTermZero, MOTECH_GPU_BLEND_SUBTRACT, Weight::Factor,
     Weight::Factor},
    {kTermDestination, kTermSource, kTermZero, MOTECH_GPU_BLEND_REVERSE_SUBTRACT, Weight::Factor,
     Weight::Factor},
    {kTermZero, kTermSource, kTermDestination, MOTECH_GPU_BLEND_REVERSE_SUBTRACT, Weight::Factor,
     Weight::All},
    {kTermZero, kTermDestination, kTermSource, MOTECH_GPU_BLEND_SUBTRACT, Weight::All,
     Weight::Factor},
    {kTermDestination, kTermZero, kTermSource, MOTECH_GPU_BLEND_ADD, Weight::All, Weight::Factor},
    {kTermDestination, kTermSource, kTermSource, MOTECH_GPU_BLEND_ADD, Weight::Inverse,
     Weight::Factor},
    {kTermZero, kTermSource, kTermSource, MOTECH_GPU_BLEND_ADD, Weight::Inverse, Weight::None},
    {kTermDestination, kTermZero, kTermZero, MOTECH_GPU_BLEND_ADD, Weight::None, Weight::Factor},
    {kTermSource, kTermZero, kTermZero, MOTECH_GPU_BLEND_ADD, Weight::Factor, Weight::None},
    {kTermZero, kTermSource, kTermZero, MOTECH_GPU_BLEND_ADD, Weight::None, Weight::None},
    {kTermZero, kTermDestination, kTermZero, MOTECH_GPU_BLEND_ADD, Weight::None, Weight::None}};

/** The blend that leaves the fragment as it is. */
constexpr MoTechGpuBlend kNoBlend = {
    0, MOTECH_GPU_BLEND_ADD, MOTECH_GPU_FACTOR_ONE, MOTECH_GPU_FACTOR_ZERO, 0.0f, 1.0f};

/** Names the device factor of a weight under the C term of ALPHA. */
MoTechGpuBlendFactor factor_of(Weight weight, int c) {
    if (weight == Weight::None) {
        return MOTECH_GPU_FACTOR_ZERO;
    }
    if (weight == Weight::All) {
        return MOTECH_GPU_FACTOR_ONE;
    }
    const bool inverse = weight == Weight::Inverse;
    switch (c) {
    case kFactorSourceAlpha:
        return inverse ? MOTECH_GPU_FACTOR_ONE_MINUS_SOURCE_ALPHA : MOTECH_GPU_FACTOR_SOURCE_ALPHA;
    case kFactorDestinationAlpha:
        return inverse ? MOTECH_GPU_FACTOR_ONE_MINUS_DESTINATION_ALPHA
                       : MOTECH_GPU_FACTOR_DESTINATION_ALPHA;
    default:
        return inverse ? MOTECH_GPU_FACTOR_ONE_MINUS_CONSTANT : MOTECH_GPU_FACTOR_CONSTANT;
    }
}

/** The blend of A equal to B, where the formula leaves D alone. */
MoTechGpuBlend lone_term(int d) {
    if (d == kTermSource) {
        return kNoBlend;
    }
    const Weight kept = d == kTermDestination ? Weight::All : Weight::None;
    return {1,   MOTECH_GPU_BLEND_ADD, MOTECH_GPU_FACTOR_ZERO, factor_of(kept, kFactorFixed), 0.0f,
            1.0f};
}

/** The blend of A and D both the source, (Cs - B) * C + Cs. The device adds the source once, so one
 *  plus C goes into its scale, which only a fixed C allows. */
std::optional<MoTechGpuBlend> source_twice(int b, int c, float constant) {
    if (c != kFactorFixed) {
        return std::nullopt;
    }
    const bool takes_destination = b == kTermDestination;
    const auto equation = takes_destination ? MOTECH_GPU_BLEND_SUBTRACT : MOTECH_GPU_BLEND_ADD;
    const auto destination =
        takes_destination ? MOTECH_GPU_FACTOR_CONSTANT : MOTECH_GPU_FACTOR_ZERO;
    return MoTechGpuBlend{1,           equation, MOTECH_GPU_FACTOR_ONE,
                          destination, constant, 1.0f + constant};
}

/** Where a pixel format keeps one channel, and the mask bit of the channel. */
struct ChannelField {
    uint32_t shift, full, bit;
};
/** The channels of a 32 bit and of a 16 bit pixel. */
constexpr ChannelField kFullFields[] = {{0, kByteMask, bridge::kMaskRed},
                                        {kGreenShift, kByteMask, bridge::kMaskGreen},
                                        {kBlueShift, kByteMask, bridge::kMaskBlue},
                                        {kAlphaShift, kByteMask, bridge::kMaskAlpha}};
constexpr ChannelField kHalfFields[] = {{0, kFiveBits, bridge::kMaskRed},
                                        {kGreenShift16, kFiveBits, bridge::kMaskGreen},
                                        {kBlueShift16, kFiveBits, bridge::kMaskBlue},
                                        {kAlphaShift16, 1u, bridge::kMaskAlpha}};

/** The compare that passes exactly the fragments the given one fails. */
MoTechGpuCompare opposite(uint32_t compare) {
    switch (compare) {
    case MOTECH_GPU_COMPARE_NEVER:
        return MOTECH_GPU_COMPARE_ALWAYS;
    case MOTECH_GPU_COMPARE_ALWAYS:
        return MOTECH_GPU_COMPARE_NEVER;
    case MOTECH_GPU_COMPARE_LESS:
        return MOTECH_GPU_COMPARE_GREATER_EQUAL;
    case MOTECH_GPU_COMPARE_LESS_EQUAL:
        return MOTECH_GPU_COMPARE_GREATER;
    case MOTECH_GPU_COMPARE_EQUAL:
        return MOTECH_GPU_COMPARE_NOT_EQUAL;
    case MOTECH_GPU_COMPARE_GREATER_EQUAL:
        return MOTECH_GPU_COMPARE_LESS;
    case MOTECH_GPU_COMPARE_GREATER:
        return MOTECH_GPU_COMPARE_LESS_EQUAL;
    case MOTECH_GPU_COMPARE_NOT_EQUAL:
        return MOTECH_GPU_COMPARE_EQUAL;
    default:
        throw std::invalid_argument("Compare names no mode");
    }
}

/** Builds the pipeline of the fragments that fail the alpha test, by the fail mode. */
MoTechGpuPipeline failing_pipeline(MoTechGpuPipeline failing, int afail) {
    failing.alpha_compare = opposite(failing.alpha_compare);
    if (afail == kAfailFrameOnly || afail == kAfailRgbOnly) {
        failing.depth_write = 0;
    }
    if (afail == kAfailDepthOnly) {
        failing.color_mask = 0;
    }
    if (afail == kAfailRgbOnly) {
        failing.color_mask &= ~bridge::kMaskAlpha;
    }
    return failing;
}

/** Splits a plan into two halves when its weight on the color can pass one. The GS counts alpha to
 *  255 with 128 as one, and a device stops at one. Two halves of the weight add up to the same. The
 *  second half lands exactly where the first one passed the depth test. */
void split_bright(bridge::PipelinePlan &plan, float strongest) {
    constexpr float kHalf = 0.5f;
    MoTechGpuPipeline &main = plan.main;
    MoTechGpuBlend &blend = main.blend;
    const bool by_alpha = blend.source == MOTECH_GPU_FACTOR_SOURCE_ALPHA && !main.force_alpha;
    const bool by_constant = blend.source == MOTECH_GPU_FACTOR_CONSTANT;
    const bool sum =
        blend.destination == MOTECH_GPU_FACTOR_ZERO || blend.destination == MOTECH_GPU_FACTOR_ONE;
    const float constant_weight = by_constant ? blend.constant : 0.0f;
    const float weight = by_alpha ? strongest : constant_weight;
    if (!blend.enabled || !sum || weight <= 1.0f) {
        return;
    }
    if (by_alpha) {
        plan.half_alpha = true;
        main.alpha_reference *= kHalf;
    } else {
        blend.constant *= kHalf;
    }
    MoTechGpuPipeline second = main;
    second.blend.destination = MOTECH_GPU_FACTOR_ONE;
    second.color_mask &= ~bridge::kMaskAlpha;
    if (main.depth_test && main.depth_write) {
        second.depth_compare = MOTECH_GPU_COMPARE_EQUAL;
    }
    second.depth_write = 0;
    plan.second = second;
}

/** Reads a channel of the packed FOGCOL as the value the target stores. The fog replaces the color
 *  after the texture, so it counts to 255 and not to 128. */
float fog_channel(uint32_t fogcol, uint32_t shift) {
    return float((fogcol >> shift) & kByteMask) / bridge::kMaxByte;
}

/** Brings a guest number to one the device takes. A PS2 float has no infinity, so a pattern the
 * host reads as one is the largest number, and one it reads as no number at all is too. */
float finite(float value) {
    if (std::isfinite(value)) {
        return value;
    }
    return std::signbit(value) ? std::numeric_limits<float>::lowest()
                               : std::numeric_limits<float>::max();
}

/** True when a factor reads the constant of the blend. */
bool reads_constant(uint32_t factor) {
    return factor == MOTECH_GPU_FACTOR_CONSTANT || factor == MOTECH_GPU_FACTOR_ONE_MINUS_CONSTANT;
}

/** True when a wrap mode reads the region bounds of the sampler. */
bool reads_region(uint32_t wrap) {
    return wrap == MOTECH_GPU_WRAP_REGION_CLAMP || wrap == MOTECH_GPU_WRAP_REGION_REPEAT;
}

/** Names a fixed factor of nothing or of all by its plain name. */
uint32_t plain_factor(uint32_t factor, float constant) {
    const bool fraction = constant != 0.0f && constant != 1.0f;
    if (!reads_constant(factor) || fraction) {
        return factor;
    }
    const bool inverse = factor == MOTECH_GPU_FACTOR_ONE_MINUS_CONSTANT;
    return (constant == 1.0f) != inverse ? MOTECH_GPU_FACTOR_ONE : MOTECH_GPU_FACTOR_ZERO;
}

/** True when a blend writes the fragment as it is. */
bool keeps_fragment(const MoTechGpuBlend &blend) {
    const bool adds_fragment =
        blend.equation == MOTECH_GPU_BLEND_ADD && blend.source == MOTECH_GPU_FACTOR_ONE;
    return adds_fragment && blend.destination == MOTECH_GPU_FACTOR_ZERO &&
           blend.source_scale == 1.0f;
}

/** Clears what no stage of the pipeline reads and writes one way what draws alike. The guest leaves
 *  old values in FIX, FOGCOL and CLAMP, turns on a depth test that always passes and blends by a
 *  whole FIX, and the device would make a new call for each although the picture is the same. */
void drop_unread(MoTechGpuPipeline &p) {
    p.blend.source = plain_factor(p.blend.source, p.blend.constant);
    p.blend.destination = plain_factor(p.blend.destination, p.blend.constant);
    if (keeps_fragment(p.blend)) {
        const float constant = p.blend.constant;
        p.blend = kNoBlend;
        p.blend.constant = constant;
    }
    // A device writes depth with the test off just as with a test that always passes.
    if (p.depth_compare == MOTECH_GPU_COMPARE_ALWAYS) {
        p.depth_test = 0;
    }
    if (!reads_constant(p.blend.source) && !reads_constant(p.blend.destination)) {
        p.blend.constant = 0.0f;
    }
    if (!p.fog) {
        std::fill(std::begin(p.fog_color), std::end(p.fog_color), 0.0f);
    }
    if (p.textured && !reads_region(p.sampler.wrap_u)) {
        p.sampler.min_u = p.sampler.max_u = 0;
    }
    if (p.textured && !reads_region(p.sampler.wrap_v)) {
        p.sampler.min_v = p.sampler.max_v = 0;
    }
}

/** The box of every pixel. */
constexpr bridge::PixelBox kEverywhere{INT_MIN, INT_MIN, INT_MAX, INT_MAX};
/** A coordinate no target reaches. */
constexpr float kBeyond = 1e6f;
/** More than a device moves an edge when it snaps a vertex to its subpixel grid. */
constexpr float kSnap = 1.0f / 16.0f;

/** The pixels whose centers lie in the bounds of the vertices of a draw, inside its scissor. A
 *  vertex in clip space is not placed yet, so such a draw may touch every pixel. */
bridge::PixelBox box_of(const MoTechGpuDraw &draw, std::span<const MoTechGpuVertex> vertices) {
    const MoTechGpuPipeline &p = draw.pipeline;
    if (p.space != MOTECH_GPU_SPACE_TARGET || draw.vertex_count == 0) {
        return kEverywhere;
    }
    float low_x = kBeyond, low_y = kBeyond, high_x = -kBeyond, high_y = -kBeyond;
    for (const MoTechGpuVertex &v : vertices.subspan(draw.first_vertex, draw.vertex_count)) {
        if (!std::isfinite(v.x) || !std::isfinite(v.y)) {
            return kEverywhere;
        }
        low_x = std::min(low_x, v.x);
        low_y = std::min(low_y, v.y);
        high_x = std::max(high_x, v.x);
        high_y = std::max(high_y, v.y);
    }
    const auto first = [](float low) {
        return int(std::ceil(std::clamp(low, -kBeyond, kBeyond) - 0.5f - kSnap));
    };
    const auto end = [](float high) {
        return int(std::floor(std::clamp(high, -kBeyond, kBeyond) - 0.5f + kSnap)) + 1;
    };
    bridge::PixelBox box{first(low_x), first(low_y), end(high_x), end(high_y)};
    if (p.scissor.width > 0 && p.scissor.height > 0) {
        box.x0 = std::max(box.x0, p.scissor.x);
        box.y0 = std::max(box.y0, p.scissor.y);
        box.x1 = std::min(box.x1, p.scissor.x + p.scissor.width);
        box.y1 = std::min(box.y1, p.scissor.y + p.scissor.height);
    }
    return box;
}

/** True when two boxes share a pixel. */
bool overlap(const bridge::PixelBox &a, const bridge::PixelBox &b) {
    return std::max(a.x0, b.x0) < std::min(a.x1, b.x1) &&
           std::max(a.y0, b.y0) < std::min(a.y1, b.y1);
}

/** True when the box shares no pixel with any member of a group, found within the reach left. */
bool passes_group(const bridge::PixelBox &box, const bridge::DrawGroup &group,
                  const bridge::CoalesceRoom &room, int &reach) {
    --reach;
    if (!overlap(box, group.box)) {
        return true;
    }
    for (size_t at = group.head;; at = room.next[at]) {
        if (reach <= 0 || overlap(box, room.boxes[at])) {
            return false;
        }
        --reach;
        if (at == group.tail) {
            return true;
        }
    }
}

/** Finds the group a draw can join: the nearest one of its pipeline, with nothing between them that
 *  shares a pixel with the draw. Null when there is none. */
bridge::DrawGroup *group_of(std::span<const MoTechGpuDraw> draws, size_t index,
                            bridge::CoalesceRoom &room) {
    int reach = bridge::kCoalesceReach;
    for (size_t g = room.groups.size(); g > 0 && reach > 0; --g) {
        bridge::DrawGroup &group = room.groups[g - 1];
        if (sys::gpu_same_pipeline(draws[group.head].pipeline, draws[index].pipeline)) {
            return &group;
        }
        if (!passes_group(room.boxes[index], group, room, reach)) {
            break;
        }
    }
    return nullptr;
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

/** Builds the device vertex of a corner at a scale. A depth past the range of the format is its
 *  largest value, as the GS stores it. */
MoTechGpuVertex place(const GsDraw &draw, const Corner &corner, float scale, float depth_scale,
                      const GsVertex &color) {
    MoTechGpuVertex out{};
    out.x = finite(corner.x * scale);
    out.y = finite(corner.y * scale);
    out.z = std::min(float(corner.shape->z) / depth_scale, 1.0f);
    out.w = 1.0f;
    const GsVertex &uv = *corner.coords;
    if (draw.texture.enabled && uv.uv) {
        out.s = uv.s / float(draw.texture.width);
        out.t = uv.t / float(draw.texture.height);
        out.q = 1.0f;
    } else {
        out.s = finite(uv.s);
        out.t = finite(uv.t);
        out.q = finite(uv.q);
    }
    out.r = bridge::unit_of(color.r);
    out.g = bridge::unit_of(color.g);
    out.b = bridge::unit_of(color.b);
    out.a = bridge::unit_of(color.a);
    out.fog = corner.shape->f / bridge::kMaxByte;
    return out;
}

/** Appends the two triangles of a quad given by four corners in order top left, top right, bottom
 *  left, bottom right. */
void push_quad(std::vector<MoTechGpuVertex> &out, const MoTechGpuVertex &tl,
               const MoTechGpuVertex &tr, const MoTechGpuVertex &bl, const MoTechGpuVertex &br) {
    out.insert(out.end(), {tl, tr, bl, tr, br, bl});
}

/** Appends a sprite: two triangles that take color, depth and fog from the second vertex. */
void append_sprite(const GsDraw &draw, float scale, float depth_scale,
                   std::vector<MoTechGpuVertex> &out) {
    const GsVertex &a = draw.vertices[0], &b = draw.vertices[1];
    const GsVertex &shade = b;
    auto at = [&](float x, float y, const GsVertex *across, const GsVertex *down) {
        Corner corner{x, y, &shade, across};
        MoTechGpuVertex v = place(draw, corner, scale, depth_scale, shade);
        const GsVertex &vertical = *down;
        if (draw.texture.enabled && vertical.uv) {
            v.t = vertical.t / float(draw.texture.height);
        } else {
            v.t = finite(vertical.t);
        }
        return v;
    };
    push_quad(out, at(a.x, a.y, &a, &a), at(b.x, a.y, &b, &a), at(a.x, b.y, &a, &b),
              at(b.x, b.y, &b, &b));
}

/** Appends one gouraud or flat triangle. */
void append_triangle(const GsDraw &draw, float scale, float depth_scale,
                     std::vector<MoTechGpuVertex> &out) {
    const GsVertex &flat = draw.vertices[2];
    for (int i = 0; i < kTriangleCorners; ++i) {
        const GsVertex &v = draw.vertices[i];
        const Corner corner{v.x, v.y, &v, &v};
        out.push_back(place(draw, corner, scale, depth_scale, draw.gouraud ? v : flat));
    }
}

/** Appends the quad along a segment, one target pixel wide at least, or around a point. */
void append_stroke(const GsDraw &draw, float scale, float depth_scale,
                   std::vector<MoTechGpuVertex> &out) {
    const GsVertex &first = draw.vertices[0];
    const GsVertex &last = draw.vertices[draw.vertex_count - 1];
    // Half the width of the stroke in GS pixels, which is never under half a target pixel.
    const float half = std::max(scale, 1.0f) * 0.5f / scale;
    const float x0 = std::floor(first.x) + 0.5f, y0 = std::floor(first.y) + 0.5f;
    const float x1 = std::floor(last.x) + 0.5f, y1 = std::floor(last.y) + 0.5f;
    const float dx = x1 - x0, dy = y1 - y0;
    const float length = std::sqrt(dx * dx + dy * dy);
    // A point has no direction, so it takes the horizontal one and grows by half on both ends.
    const float ux = length > 0 ? dx / length : 1.0f;
    const float uy = length > 0 ? dy / length : 0.0f;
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

/** Converts the inclusive scissor into the target pixels whose centers it holds, as the device
 *  decides for a triangle. Two scissors that share an edge then share no pixel. */
sys::Rect scissor_rect(const GsTarget &target, sys::Scale scale) {
    if (target.sx1 < target.sx0 || target.sy1 < target.sy0) {
        return {0, 0, 0, 0};
    }
    const int x0 = int(scale.edge(target.sx0)), y0 = int(scale.edge(target.sy0));
    return {x0, y0, int(scale.edge(target.sx1 + 1)) - x0, int(scale.edge(target.sy1 + 1)) - y0};
}

/** Places a run by its two edges, kept inside the limit. */
Span span_of(sys::Scale scale, int gs, int count, int limit) {
    const int first = int(std::min<int64_t>(scale.edge(gs), limit - 1));
    const int64_t end = std::clamp<int64_t>(scale.edge(gs + count), first + 1, limit);
    return {first, int(end) - first};
}

/** Fills in what every GS draw shares. */
MoTechGpuPipeline base_pipeline(MoTechGpuSpace space, sys::Rect scissor) {
    MoTechGpuPipeline p{};
    p.space = space;
    p.one = kUnitByte / kMaxByte;
    p.blend = kNoBlend;
    p.alpha_compare = MOTECH_GPU_COMPARE_ALWAYS;
    p.depth_compare = MOTECH_GPU_COMPARE_ALWAYS;
    p.color_mask = kMaskAll;
    p.scissor = sys::gpu_rect(scissor);
    return p;
}

/** Fills in what every texture shares. */
MoTechGpuSampler base_sampler(uint32_t texture) {
    MoTechGpuSampler sampler{};
    sampler.texture = texture;
    sampler.wrap_u = MOTECH_GPU_WRAP_REPEAT;
    sampler.wrap_v = MOTECH_GPU_WRAP_REPEAT;
    sampler.function = MOTECH_GPU_TEX_MODULATE;
    sampler.alpha_from_texture = 1;
    sampler.uv_scale = 1.0f;
    return sampler;
}

/** Folds the TEX0, TEX1 and CLAMP state of a draw into a sampler. The device lists the texture
 *  functions and the wrap modes in the order of the registers. */
MoTechGpuSampler make_sampler(const GsTexture &texture, uint32_t name, float uv_scale) {
    const bool bad_function = texture.tfx < 0 || texture.tfx > kTexFunctionMax;
    const bool bad_wrap_u = texture.wms < 0 || texture.wms > kWrapMax;
    const bool bad_wrap_v = texture.wmt < 0 || texture.wmt > kWrapMax;
    if (bad_function || bad_wrap_u || bad_wrap_v) {
        throw std::invalid_argument("A texture names a reserved function or wrap mode");
    }
    MoTechGpuSampler sampler = base_sampler(name);
    sampler.linear = texture.mag_linear;
    const bool mip_blends =
        texture.min_filter == kMinNearestMipLinear || texture.min_filter == kMinLinearMipLinear;
    sampler.mip_linear = texture.max_level > 0 && mip_blends;
    sampler.wrap_u = uint32_t(texture.wms);
    sampler.wrap_v = uint32_t(texture.wmt);
    sampler.min_u = texture.minu;
    sampler.max_u = texture.maxu;
    sampler.min_v = texture.minv;
    sampler.max_v = texture.maxv;
    sampler.function = uint32_t(texture.tfx);
    sampler.alpha_from_texture = texture.tcc;
    sampler.lod_bias = texture.lod_bias;
    sampler.uv_scale = uv_scale;
    return sampler;
}

/** Turns FBMASK into the channel bits a draw writes. A mask that is not whole channels is flagged
 *  and every channel is written. */
uint32_t color_mask(const GsTarget &target, Unsupported &lost) {
    bool partial = false;
    uint32_t held = 0;
    const bool full = storage_of(target.fpsm) == Storage::Full;
    for (const ChannelField &field : full ? kFullFields : kHalfFields) {
        const uint32_t value = (target.fbmask >> field.shift) & field.full;
        const bool torn = value != 0 && value != field.full;
        partial = partial || torn;
        held |= value == field.full ? field.bit : 0;
    }
    if (partial) {
        lost.mask = true;
        return kMaskAll;
    }
    return kMaskAll & ~held;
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

/** Reads the alphas of the vertices that shade and multiplies the largest by that of the texture. A
 *  texture function other than modulate does not weigh the texel by the vertex, so it counts as
 *  none. */
float strongest_alpha(const GsDraw &draw, bool textured, uint32_t texture_alpha) {
    const bool blends = draw.gouraud && draw.kind != GsPrimitive::Sprite;
    float byte = draw.vertices[draw.vertex_count - 1].a;
    for (int i = 0; blends && i < draw.vertex_count; ++i) {
        byte = std::max(byte, draw.vertices[i].a);
    }
    if (!textured || !draw.texture.tcc) {
        return unit_of(byte);
    }
    const bool modulates = draw.texture.tfx == int(MOTECH_GPU_TEX_MODULATE);
    return modulates ? unit_of(byte) * unit_of(float(texture_alpha)) : 0.0f;
}

/** Tells a draw that leaves nothing of the picture under it. */
bool replaces(const MoTechGpuPipeline &pipeline) {
    constexpr uint32_t kMaskColor = kMaskRed | kMaskGreen | kMaskBlue;
    const bool nearer = pipeline.depth_compare == MOTECH_GPU_COMPARE_GREATER_EQUAL ||
                        pipeline.depth_compare == MOTECH_GPU_COMPARE_GREATER;
    const bool covers =
        !pipeline.blend.enabled || pipeline.blend.destination == MOTECH_GPU_FACTOR_ZERO;
    const bool occluder = covers && nearer && pipeline.depth_test;
    return occluder && pipeline.depth_write && (pipeline.color_mask & kMaskColor) == kMaskColor;
}

/** Plans the pipelines of one draw. */
PipelinePlan plan_pipeline(const GsDraw &draw, sys::Rect scissor, const MoTechGpuSampler *sampler,
                           float strongest, Unsupported &lost) {
    const GsPixelState &state = draw.state;
    PipelinePlan plan;
    MoTechGpuPipeline &p = plan.main;
    p = base_pipeline(MOTECH_GPU_SPACE_TARGET, scissor);
    if (const auto blend = gs_blend(state)) {
        p.blend = *blend;
    } else {
        lost.blend = true;
    }
    lost.pabe = state.abe && state.pabe;
    lost.date = state.date;
    lost.colclamp = !state.colclamp;
    if (state.ate && gs_alpha_compare(state.atst) != MOTECH_GPU_COMPARE_ALWAYS) {
        p.alpha_test = 1;
        p.alpha_compare = gs_alpha_compare(state.atst);
        p.alpha_reference = float(state.aref) / kFixUnit;
    }
    if (state.zte) {
        p.depth_test = 1;
        p.depth_compare = gs_depth_compare(state.ztst);
    }
    p.depth_write = !draw.target.zmsk;
    p.color_mask = color_mask(draw.target, lost);
    if (sampler) {
        p.textured = 1;
        p.sampler = *sampler;
    }
    p.fog = state.fge;
    p.fog_color[0] = fog_channel(state.fogcol, 0);
    p.fog_color[1] = fog_channel(state.fogcol, kGreenShift);
    p.fog_color[2] = fog_channel(state.fogcol, kBlueShift);
    p.force_alpha = state.fba;
    drop_unread(p);
    if (p.alpha_test && state.afail != kAfailKeep) {
        if (state.afail < kAfailKeep || state.afail > kAfailRgbOnly) {
            throw std::invalid_argument("TEST AFAIL names a reserved mode");
        }
        plan.failing = failing_pipeline(p, state.afail);
    }
    split_bright(plan, strongest);
    return plan;
}

/** Groups the draws by pipeline and lists the groups one after the other. */
void coalesce(std::span<const MoTechGpuDraw> draws, std::span<const MoTechGpuVertex> vertices,
              CoalesceRoom &room) {
    room.boxes.clear();
    room.groups.clear();
    room.next.assign(draws.size(), 0);
    for (size_t i = 0; i < draws.size(); ++i) {
        room.boxes.push_back(box_of(draws[i], vertices));
        const PixelBox &box = room.boxes[i];
        DrawGroup *group = group_of(draws, i, room);
        if (!group) {
            room.groups.push_back({i, i, box});
            continue;
        }
        room.next[group->tail] = i;
        group->tail = i;
        group->box = {std::min(group->box.x0, box.x0), std::min(group->box.y0, box.y0),
                      std::max(group->box.x1, box.x1), std::max(group->box.y1, box.y1)};
    }
    room.draws.clear();
    for (const DrawGroup &group : room.groups) {
        for (size_t at = group.head;; at = room.next[at]) {
            room.draws.push_back(draws[at]);
            if (at == group.tail) {
                break;
            }
        }
    }
}

/** Appends the triangles of a primitive. */
void append_vertices(const GsDraw &draw, sys::Scale scale, std::vector<MoTechGpuVertex> &out) {
    if (draw.vertex_count != expected_vertices(draw.kind)) {
        throw std::invalid_argument("A primitive carries the wrong number of vertices");
    }
    const float factor = scale.factor();
    const float depth_scale = float(depth_max(draw.target.zpsm));
    switch (draw.kind) {
    case GsPrimitive::Sprite:
        append_sprite(draw, factor, depth_scale, out);
        break;
    case GsPrimitive::Triangle:
        append_triangle(draw, factor, depth_scale, out);
        break;
    case GsPrimitive::Point:
    case GsPrimitive::Line:
        append_stroke(draw, factor, depth_scale, out);
        break;
    }
}
} // namespace bridge

/** Folds ALPHA into a blend. */
std::optional<MoTechGpuBlend> gs_blend(const GsPixelState &state) {
    if (!state.abe) {
        return kNoBlend;
    }
    for (int term : {state.ab_a, state.ab_b, state.ab_d}) {
        if (term < kTermSource || term > kTermZero) {
            throw std::invalid_argument("ALPHA A, B or D names a reserved value");
        }
    }
    if (state.ab_c < kFactorSourceAlpha || state.ab_c > kFactorFixed) {
        throw std::invalid_argument("ALPHA C names a reserved value");
    }
    const float constant = float(state.fix) / kFixUnit;
    if (state.ab_a == state.ab_b) {
        return lone_term(state.ab_d);
    }
    if (state.ab_a == kTermSource && state.ab_d == kTermSource) {
        return source_twice(state.ab_b, state.ab_c, constant);
    }
    for (const AlphaRow &row : kAlphaRows) {
        if (row.a == state.ab_a && row.b == state.ab_b && row.d == state.ab_d) {
            return MoTechGpuBlend{1,
                                  row.equation,
                                  factor_of(row.source, state.ab_c),
                                  factor_of(row.destination, state.ab_c),
                                  constant,
                                  1.0f};
        }
    }
    return std::nullopt;
}

/** Reads the ATST mode, which lists the eight modes in the order of the device. */
MoTechGpuCompare gs_alpha_compare(int atst) {
    constexpr int kModes = 8;
    if (atst < 0 || atst >= kModes) {
        throw std::invalid_argument("TEST ATST names no mode");
    }
    return static_cast<MoTechGpuCompare>(atst);
}

/** Reads the ZTST mode: never, always, greater or equal, greater. */
MoTechGpuCompare gs_depth_compare(int ztst) {
    switch (ztst) {
    case 0:
        return MOTECH_GPU_COMPARE_NEVER;
    case 1:
        return MOTECH_GPU_COMPARE_ALWAYS;
    case 2:
        return MOTECH_GPU_COMPARE_GREATER_EQUAL;
    case kZtstGreater:
        return MOTECH_GPU_COMPARE_GREATER;
    default:
        throw std::invalid_argument("TEST ZTST names no mode");
    }
}

/** Sizes a target for a scale. */
sys::Size gs_target_size(uint32_t fbw, int rows, sys::Scale scale) {
    if (scale.num <= 0 || scale.den <= 0) {
        throw std::invalid_argument("A scale is above zero");
    }
    const int64_t width = scale.edge(int(fbw) * bridge::kPixelsPerFbw);
    return {int(std::max<int64_t>(width, 1)), int(std::max<int64_t>(scale.edge(rows), 1))};
}

/** Places a display rectangle in target pixels by its four edges. */
sys::Rect display_source(const GsDisplay &display, sys::Scale scale) {
    const auto length = [&](int from, int count) {
        return std::max(int(scale.edge(from + count) - scale.edge(from)), count > 0 ? 1 : 0);
    };
    return {int(scale.edge(display.x)), int(scale.edge(display.y)),
            length(display.x, display.width), length(display.y, display.height)};
}
} // namespace dfs::renderer
