// SPDX-License-Identifier: GPL-3.0-or-later
/** The native UI overlay as the presentation layer sees it: ordered runs of textured quads in a
 *  design space. The GPU device uploads each texture once under its key, so a menu or the frame
 *  counter never composes pixels on the CPU. A frame owns its quads, so it can cross threads. */
#pragma once
#include "sys_public.h"
#include <cstdint>
#include <vector>

extern "C" {
#include <motech/gpu.h>
}

namespace dfs::sys {
/** How many channels a vertex color has: red, green, blue and alpha. */
inline constexpr int kColorChannels = 4;

/** Quads and then triangles drawn in order with one texture and blend. Key 0 draws untextured with
 * the vertex color alone. */
struct OverlayRun {
    uint64_t key = 0;
    Size texture_size{};
    /** 0xAABBGGRR texels, row 0 on top. Read only when a device has not seen the key. The owner
     *  keeps them alive until the frame is presented. */
    const uint32_t *texels = nullptr;
    bool linear = false;
    /** How many texels lie between a glyph edge and the end of its distance field, when the alpha
     *  is a distance and no coverage. Zero for a plain texture. */
    float field_spread = 0.0f;
    std::vector<MoTechGpuOverlayQuad> quads;
    /** How the run combines with the pixels below it. */
    MoTechGpuOverlayBlend blend = MOTECH_GPU_OVERLAY_BLEND_SOURCE_OVER;
    /** Wraps texture coordinates past 0 to 1 instead of holding them at the edge. */
    bool repeat = false;
    /** Triangles drawn after the quads: three indices into the vertices for each. */
    std::vector<MoTechGpuOverlayVertex> vertices;
    std::vector<uint32_t> indices;
};

/** Everything the overlay draws over one frame, in draw order. */
struct OverlayFrame {
    Size design{}; /**< The space the quads are placed in. */
    std::vector<OverlayRun> runs;
    /** Says whether the frame draws nothing. */
    bool empty() const {
        return runs.empty();
    }
};
} // namespace dfs::sys
