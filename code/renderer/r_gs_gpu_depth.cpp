// SPDX-License-Identifier: GPL-3.0-or-later
// The depth the guest reads back. The game copies its Z buffer to memory and tests its glows
// against it, and the device keeps depth in a plane no readback reaches. So a Z buffer the guest
// has read once gets a color view: every draw that writes depth runs once more into it, passing
// only where its depth is the stored one, and a ramp texture turns that depth into the color.
#include "r_gs_gpu_bridge.h"
#include <algorithm>
#include <cmath>

namespace dfs::renderer::bridge {
namespace {
/** The side of the ramp: one byte of the value on each axis. */
constexpr int kRampSide = 256;
/** The largest value of a 16 bit depth. */
constexpr float kDepth16 = 65535.0f;
/** Added to a value before it names a texel, so that float error never takes it one below. */
constexpr float kRampBias = 1.0f / 16.0f;
/** The opaque alpha of a ramp texel and of a clear of the view. */
constexpr uint32_t kOpaque = 0xFF000000u;
/** The bits of a view pixel that hold the depth: the low byte red and the high byte green. */
constexpr uint32_t kDepthBits = 0xFFFFu;
/** The vertices of the two triangles of the probe. */
constexpr uint32_t kProbeVertices = 6;

/** The pixel of the view that stands for a depth of 0 to 1. */
uint32_t encoded(float depth) {
    return kOpaque | uint32_t(std::clamp(depth * kDepth16 + kRampBias, 0.0f, kDepth16));
}

/** Points a vertex at the texel of its own depth. A clip space vertex stores 1 - z / w, which is
 *  affine on the screen, so its coordinates are weighed by w and divided by it again. */
MoTechGpuVertex ramped(const MoTechGpuVertex &from, MoTechGpuSpace space) {
    MoTechGpuVertex v = from;
    const float w = space == MOTECH_GPU_SPACE_CLIP ? v.w : 1.0f;
    const float depth = space == MOTECH_GPU_SPACE_CLIP ? 1.0f - v.z / v.w : v.z;
    const float value = depth * kDepth16 + kRampBias;
    v.s = value / float(kRampSide) * w;
    v.t = value / float(kRampSide * kRampSide) * w;
    v.q = w;
    v.fog = 0.0f;
    return v;
}

/** Says whether the format is a 16 bit depth, the only kind a view holds. */
bool depth16(int psm) {
    return psm == kPsmZ16 || psm == kPsmZ16S;
}

/** Says whether the depth of a target answers a read: both 16 bit, at the width of the target and
 *  inside the rows it holds. */
bool answers(const TargetRec &rec, int psm, uint32_t bw, sys::Rect rect) {
    const bool formats = depth16(psm) && depth16(rec.depth_psm) && bw == rec.key.width;
    const bool starts = rect.w > 0 && rect.h > 0 && rect.x >= 0;
    const bool inside_width = formats && starts && rect.y >= 0;
    return inside_width && rect.x + rect.w <= int(rec.key.width) * kPixelsPerFbw &&
           rect.y + rect.h <= rec.rows;
}
} // namespace

/** Collects the draws of the ordered pass that write depth, pointed at the ramp. It reads the
 *  vertices of the pass, so it runs before they move to the list. */
void Bridge::stage_depth_draws() {
    depth_draws_.clear();
    depth_vertices_.clear();
    for (const MoTechGpuDraw &draw : room_.draws) {
        const MoTechGpuPipeline &from = draw.pipeline;
        if (!from.depth_write) {
            continue;
        }
        const auto space = static_cast<MoTechGpuSpace>(from.space);
        MoTechGpuPipeline p = base_pipeline(space, {0, 0, 0, 0});
        p.scissor = from.scissor;
        p.one = 1.0f; // the texel bytes are the value
        p.depth_test = 1;
        p.depth_compare = MOTECH_GPU_COMPARE_EQUAL;
        p.textured = 1;
        p.sampler = base_sampler(depth_ramp_);
        p.sampler.function = MOTECH_GPU_TEX_DECAL;
        const auto first = uint32_t(depth_vertices_.size());
        for (uint32_t i = 0; i < draw.vertex_count; ++i) {
            depth_vertices_.push_back(ramped(pass_.vertices[draw.first_vertex + i], space));
        }
        depth_draws_.push_back({p, first, draw.vertex_count});
    }
}

/** Brings the view up to the pass just recorded: clears it where the pass cleared the depth and
 *  draws the staged values against the depth plane of the target. */
void Bridge::record_depth_pass(const TargetRec &rec, std::optional<float> cleared) {
    if (!cleared && depth_draws_.empty()) {
        return;
    }
    MoTechGpuPassCommand pass{};
    pass.color = rec.depth_view;
    pass.depth = rec.name;
    pass.clears_color = cleared ? 1 : 0;
    pass.clear_color = cleared ? encoded(*cleared) : 0;
    if (!depth_draws_.empty()) {
        const uint32_t base = list_.add_vertices(depth_vertices_);
        for (MoTechGpuDraw &draw : depth_draws_) {
            draw.first_vertex += base;
        }
    }
    list_.pass(pass, depth_draws_);
}

/** Uploads the ramp once: the texel at x and y holds the value whose low byte is x. */
void Bridge::make_depth_ramp() {
    if (depth_ramp_ != MOTECH_GPU_NO_NAME) {
        return;
    }
    std::vector<uint32_t> texels(size_t(kRampSide) * size_t(kRampSide));
    for (size_t i = 0; i < texels.size(); ++i) {
        texels[i] = kOpaque | uint32_t(i);
    }
    depth_ramp_ = next_name_++;
    list_.create_texture(depth_ramp_, {kRampSide, kRampSide}, 1);
    list_.upload_texture(depth_ramp_, 0, {kRampSide, kRampSide}, std::move(texels));
}

/** Makes the view of a target, which starts at the farthest value. */
void Bridge::make_depth_view(TargetRec &rec) {
    make_depth_ramp();
    rec.depth_view = next_name_++;
    list_.create_target(rec.depth_view, rec.size, false);
}

/** Sizes the view like its target after the target changed, and starts it over when the depth of
 *  the target did. */
void Bridge::resize_depth_view(const TargetRec &rec, bool depth_lost) {
    if (rec.depth_view == MOTECH_GPU_NO_NAME) {
        return;
    }
    list_.resize_target(rec.depth_view, rec.size);
    if (depth_lost) {
        MoTechGpuPassCommand pass{};
        pass.color = rec.depth_view;
        pass.clears_color = 1;
        pass.clear_color = encoded(0.0f);
        list_.pass(pass, {});
    }
}

/** Finds the target that last wrote the depth buffer at the base, null when none holds it. */
TargetRec *Bridge::depth_owner(uint32_t bp) {
    TargetRec *latest = nullptr;
    for (auto &entry : targets_) {
        TargetRec &rec = entry.second;
        const bool newer = !latest || rec.depth_tick > latest->depth_tick;
        if (rec.depth_base == bp && newer) {
            latest = &rec;
        }
    }
    return latest;
}

/** Draws the GS pixel centers of a scaled view into a target of one pixel per GS pixel and returns
 *  its name, so the readback carries no more than the guest reads. */
uint32_t Bridge::probe_of(const TargetRec &rec, sys::Rect rect) {
    const sys::Size wanted{rect.w, rect.h};
    DepthProbe &probe = probe_;
    const bool resized = probe.from.w != rec.size.w || probe.from.h != rec.size.h;
    if (probe.texture != MOTECH_GPU_NO_NAME && resized) {
        list_.destroy_texture(probe.texture);
        probe.texture = MOTECH_GPU_NO_NAME;
    }
    if (probe.texture == MOTECH_GPU_NO_NAME) {
        probe.texture = next_name_++;
        probe.from = rec.size;
        list_.create_texture(probe.texture, probe.from, 1);
    }
    if (probe.target == MOTECH_GPU_NO_NAME) {
        probe.target = next_name_++;
        probe.size = wanted;
        list_.create_target(probe.target, wanted, false);
    } else if (probe.size.w != wanted.w || probe.size.h != wanted.h) {
        probe.size = wanted;
        list_.resize_target(probe.target, wanted);
    }
    list_.copy_target(rec.depth_view, probe.texture, {0, 0, rec.size.w, rec.size.h});
    MoTechGpuPipeline pipeline = base_pipeline(MOTECH_GPU_SPACE_TARGET, {0, 0, 0, 0});
    pipeline.one = 1.0f;
    pipeline.textured = 1;
    pipeline.sampler = base_sampler(probe.texture);
    pipeline.sampler.function = MOTECH_GPU_TEX_DECAL;
    pipeline.sampler.wrap_u = pipeline.sampler.wrap_v = MOTECH_GPU_WRAP_CLAMP;
    const float factor = scale_.factor();
    const float left = float(rect.x) * factor / float(rec.size.w);
    const float right = float(rect.x + rect.w) * factor / float(rec.size.w);
    const float top = float(rect.y) * factor / float(rec.size.h);
    const float bottom = float(rect.y + rect.h) * factor / float(rec.size.h);
    auto corner = [&](int x, int y) {
        MoTechGpuVertex v{};
        v.x = float(x * rect.w);
        v.y = float(y * rect.h);
        v.s = x != 0 ? right : left;
        v.t = y != 0 ? bottom : top;
        v.w = v.q = v.r = v.g = v.b = v.a = 1.0f;
        return v;
    };
    const MoTechGpuVertex quad[kProbeVertices] = {corner(0, 0), corner(1, 0), corner(0, 1),
                                                  corner(1, 0), corner(1, 1), corner(0, 1)};
    MoTechGpuPassCommand pass{};
    pass.color = probe.target;
    const MoTechGpuDraw draw{pipeline, list_.add_vertices(quad), kProbeVertices};
    list_.pass(pass, {&draw, 1});
    return probe.target;
}

/** Reads the depth buffer at the base for the guest. The first read of a Z buffer makes its views
 *  and answers with the nearest value everywhere: no depth of it is known yet, and a glow that
 *  waits one field is right where one that shines through a wall is not. */
std::vector<uint16_t> Bridge::depth_needed(int psm, uint32_t bp, uint32_t bw, sys::Rect rect) {
    TargetRec *rec = depth_owner(bp);
    if (!rec) {
        return {};
    }
    if (!answers(*rec, psm, bw, rect)) {
        ++counters.unsupported_alias;
        return {};
    }
    const size_t pixels = size_t(rect.w) * size_t(rect.h);
    flush_pass();
    if (rec->depth_view == MOTECH_GPU_NO_NAME) {
        for (auto &entry : targets_) {
            if (entry.second.depth_base == bp && entry.second.depth_view == MOTECH_GPU_NO_NAME) {
                make_depth_view(entry.second);
            }
        }
        flush_list();
        return std::vector<uint16_t>(pixels, uint16_t(kDepthBits));
    }
    uint32_t source = rec->depth_view;
    sys::Rect from = rect;
    if (scale_.num != scale_.den) {
        source = probe_of(*rec, rect);
        from = {0, 0, rect.w, rect.h};
    }
    flush_list();
    const std::vector<uint32_t> read = sys::gpu_readback(source, from);
    ++counters.readbacks;
    ++counters.depth_reads;
    std::vector<uint16_t> depth(pixels);
    std::transform(read.begin(), read.end(), depth.begin(),
                   [](uint32_t pixel) { return uint16_t(pixel & kDepthBits); });
    return depth;
}

/** Destroys the objects of the depth views that belong to no target. */
void Bridge::drop_depth_objects() {
    for (const uint32_t texture : {depth_ramp_, probe_.texture}) {
        if (texture != MOTECH_GPU_NO_NAME) {
            list_.destroy_texture(texture);
        }
    }
    if (probe_.target != MOTECH_GPU_NO_NAME) {
        list_.destroy_target(probe_.target);
    }
    depth_ramp_ = MOTECH_GPU_NO_NAME;
    probe_ = {};
}
} // namespace dfs::renderer::bridge
