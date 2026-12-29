// SPDX-License-Identifier: GPL-3.0-or-later
/** The renderer bridge between the GS decode and the GPU. The shim fills one GsDraw per kicked
 *  primitive and hands it here. The bridge owns the targets, the texture cache and the recording of
 *  device lists, and the renderer never includes a shim header. Every base pointer in this
 *  header is in GS blocks of 64 words, the unit of BITBLTBUF and TEX0, so a FRAME or ZBUF page
 *  number is multiplied by 32 before it reaches the bridge. */
#pragma once
#include "r_native.h"
#include "sys/sys_gpu.h"
#include <cstdint>
#include <cstdio>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace dfs::renderer {
/** The width of the GS address space in pixels, which no display or target passes. */
inline constexpr int kGsSpanPixels = 2048;
/** The mip levels a GS texture can name. */
inline constexpr size_t kGsMaxLevels = 7;
/** The vertices of the largest primitive the bridge takes, a triangle. */
inline constexpr int kGsMaxVertices = 3;

/** A GS vertex after the draw offset, in GS pixels. Colors are the guest bytes, 128 is one. */
struct GsVertex {
    float x, y;
    uint32_t z;
    float r, g, b, a;
    float s, t, q;
    float f;
    bool uv;
};
/** The kinds of primitive the bridge turns into triangles. */
enum class GsPrimitive : uint8_t { Point, Line, Triangle, Sprite };
/** FRAME, ZBUF and SCISSOR of the context, decoded. The scissor is inclusive. */
struct GsTarget {
    int fpsm, zpsm;
    uint32_t fbp, fbw, zbp, fbmask;
    bool zmsk;
    int sx0, sx1, sy0, sy1;
    bool half_row = false; /**< XYOFFSET lifts the picture by half a row, for the other field. */
};
/** TEST, ALPHA, PABE, COLCLAMP, FBA and FOGCOL as the guest set them, plus the PRIM flags. */
struct GsPixelState {
    bool ate, zte, date, datm, abe, pabe, fge, colclamp, fba;
    int atst, aref, afail, ztst, ab_a, ab_b, ab_c, ab_d, fix;
    uint32_t fogcol;
    bool operator==(const GsPixelState &) const = default;
};
/** The texture of a draw: one registered lift per mip level, or none when the texture pages sit
 *  on a live target, which the bridge then samples through a target copy. */
struct GsTexture {
    bool enabled = false;
    int psm, wms, wmt, tfx, min_filter, max_level, minu, maxu, minv, maxv;
    bool tcc, mag_linear;
    float lod_bias;
    TextureHandle levels[kGsMaxLevels];
    uint32_t tbp, tbw;
    int width, height;
};
/** One primitive as the shim decoded it. */
struct GsDraw {
    GsPrimitive kind;
    int vertex_count;
    GsVertex vertices[kGsMaxVertices];
    bool gouraud;
    GsTarget target;
    GsPixelState state;
    GsTexture texture;
};
/** PMODE, DISPFB, DISPLAY and SMODE2 decoded: the shown buffer, its rectangle in GS pixels, and
 *  whether the guest draws fields with the parity of this one. */
struct GsDisplay {
    uint32_t fbp, fbw;
    int psm;
    int x, y, width, height;
    bool fields;
    int parity;
};
/** Counts the GS report prints. Every unsupported count names a feature the GPU path skipped. */
struct GsGpuCounters {
    uint64_t draws, sprites, triangles, points_lines, native_draws, clears, passes, lists;
    uint64_t texture_uploads, texture_bytes, target_uploads, target_copies, readbacks;
    /** Draws whose alpha weighs the color by more than one, which the GS allows up to 255 / 128. */
    uint64_t bright;
    uint64_t unsupported_blend, unsupported_mask, unsupported_date, unsupported_pabe,
        unsupported_colclamp, unsupported_alias, unsupported_texture;
    /** Draws whose pipelines came from the plan cache, and draws that had to plan them. */
    uint64_t plan_hits, plan_misses;
    /** Readbacks of a depth buffer, which readbacks counts too. */
    uint64_t depth_reads;
    /** Frames drawn again for a present between two ticks. */
    uint64_t redraws;
};
/** Writes the later view of what was drawn at a camera tick. False when the tick is unknown. */
using LaterView = std::function<bool(uint64_t tick, float (&view)[sys::kMatrixFloats])>;

/** Sets the internal resolution of the targets over GS pixels, from the next draw on. The bridge
 *  lowers it until every target fits the device. Fails fast on a scale that is not above zero. Any
 *  thread. */
void gs_gpu_set_scale(sys::Scale scale);
/** The share of its stretched width a 2D draw keeps at a view aspect scale, which is the placed
 *  aspect over 4 by 3. One for a 4 by 3 picture. */
[[nodiscard]] float gs_2d_squeeze(float aspect_scale);
/** Says how the 2D draws of the guest are placed: the share of its width each keeps, whether
 *  elements at the sides hold to them, and the percent of each dimension that the elements at the
 *  edges of a gameplay picture move in by. */
void gs_gpu_set_layout(float squeeze, bool corners, float safe_percent);
/** Records one primitive. Raster thread. */
void gs_gpu_draw(const GsDraw &draw);
/** Records the quads or mesh of a native draw id into the current target. Raster thread. */
void gs_gpu_native_draw(uint64_t id, const GsTarget &target, const GsPixelState &state);
/** Says whether a texture descriptor reads pages a live target owns. Raster thread. */
[[nodiscard]] bool gs_gpu_target_covers(int psm, uint32_t bp, uint32_t bw, sys::Size size);
/** Uploads guest pixels written into target pages, as 0xAABBGGRR of rect. Raster thread. */
void gs_gpu_vram_written(int psm, uint32_t bp, uint32_t bw, sys::Rect rect,
                         std::span<const uint32_t> rgba);
/** Reads target pages back as 0xAABBGGRR of rect before the guest reads them. Blocks. Empty when
 *  no live target owns the pages. */
std::vector<uint32_t> gs_gpu_vram_needed(int psm, uint32_t bp, uint32_t bw, sys::Rect rect);
/** Reads rect of a 16 bit depth buffer before the guest reads it, bp being the base of ZBUF in
 *  blocks. Blocks. Empty when no live target holds that depth. */
std::vector<uint16_t> gs_gpu_depth_needed(int psm, uint32_t bp, uint32_t bw, sys::Rect rect);
/** Ends the field: names the display target and flushes the open pass. False with no display. */
[[nodiscard]] bool gs_gpu_present(const GsDisplay &display, sys::GpuDisplay &out);
/** Draws the frame of a display that gs_gpu_present named again, its meshes that know their tick
 *  seen from the later view and everything else as it was. It goes into targets of the bridge,
 * which the display then names, and the targets of the guest stay as they are. False, with the
 * display unchanged, when no mesh moves or the frame is not kept: it is too old, it did not start
 * with a clear of color and depth, or an object it needs is gone. Any thread. */
[[nodiscard]] bool gs_gpu_redraw(sys::GpuDisplay &display, const LaterView &later);
/** Drops every target and cached texture and zeroes the counters, for a GS reset and the tests. */
void gs_gpu_reset();
/** Reads the counters of the bridge. */
const GsGpuCounters &gs_gpu_counters();
/** Prints the counters as the GS report lines. */
void gs_gpu_report(std::FILE *out);

/** Folds ALPHA and PABE into one blend. An empty result is a combination the GPU cannot express. */
std::optional<MoTechGpuBlend> gs_blend(const GsPixelState &state);
/** Maps TEST ATST to the alpha test compare. */
MoTechGpuCompare gs_alpha_compare(int atst);
/** Maps TEST ZTST to the depth compare. */
MoTechGpuCompare gs_depth_compare(int ztst);
/** Sizes a target: fbw times 64 wide and rows high, each at the scale, each at least one. */
sys::Size gs_target_size(uint32_t fbw, int rows, sys::Scale scale);
/** Places the display rectangle in target pixels at a scale. */
sys::Rect display_source(const GsDisplay &display, sys::Scale scale);
} // namespace dfs::renderer
