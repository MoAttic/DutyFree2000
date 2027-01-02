// SPDX-License-Identifier: GPL-3.0-or-later
// The depth the guest reads back. The game copies its Z buffer to memory and tests its glows
// against it, and the device keeps depth in a plane no readback reaches. So a read shows the plane
// in a color target of one pixel per GS pixel and reads that. It costs one draw of four vertices,
// whatever the world holds, and no draw of the world runs twice.
#include "r_gs_gpu_bridge.h"
#include <algorithm>

namespace dfs::renderer::bridge {
namespace {
/** The bits of a shown pixel that hold the depth: the low byte red and the high byte green. */
constexpr uint32_t kDepthBits = 0xFFFFu;

/** Says whether the format is a 16 bit depth, the only kind that a pixel holds whole. */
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

/** Shows the depth plane of a target in the color target for reads. Each pixel takes the depth
 *  under the center of its GS pixel, so the readback carries no more than the guest reads. */
void Bridge::show_depth(const TargetRec &rec) {
    const sys::Size wanted{int(rec.key.width) * kPixelsPerFbw, rec.rows};
    if (depth_shown_ == MOTECH_GPU_NO_NAME) {
        depth_shown_ = next_name_++;
        list_.create_target(depth_shown_, wanted, false);
    } else if (depth_size_.w != wanted.w || depth_size_.h != wanted.h) {
        list_.resize_target(depth_shown_, wanted);
    }
    depth_size_ = wanted;
    list_.show_depth(depth_shown_, rec.name, {0, 0, rec.size.w, rec.size.h});
}

/** Reads the depth buffer at the base for the guest. */
std::vector<uint16_t> Bridge::depth_needed(int psm, uint32_t bp, uint32_t bw, sys::Rect rect) {
    const TargetRec *rec = depth_owner(bp);
    if (!rec) {
        return {};
    }
    if (!answers(*rec, psm, bw, rect)) {
        ++counters.unsupported_alias;
        return {};
    }
    flush_pass();
    show_depth(*rec);
    flush_list();
    const std::vector<uint32_t> read = sys::gpu_readback(depth_shown_, rect);
    ++counters.readbacks;
    ++counters.depth_reads;
    std::vector<uint16_t> depth(read.size());
    std::transform(read.begin(), read.end(), depth.begin(),
                   [](uint32_t pixel) { return uint16_t(pixel & kDepthBits); });
    return depth;
}

} // namespace dfs::renderer::bridge
