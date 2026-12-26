// SPDX-License-Identifier: GPL-3.0-or-later
// The display registers of the GS decoded into the buffer the guest shows. PMODE picks the circuit,
// DISPFB the buffer and the corner of the shown rectangle, DISPLAY its size through the
// magnification, and SMODE2 with the scissor says whether the guest draws one field at a time. The
// renderer bridge turns the result into the GPU target to show.
#include "gs/gs_draw_state.h"
#include "renderer/r_gs_gpu.h"
#include <algorithm>

using namespace dfs::gs_draw;

namespace {
// The bits of the DISPFB fields.
constexpr uint64_t kDispfbBaseMask = 0x1FF, kDispfbWidthMask = 63, kDispfbPsmMask = 31;
constexpr int kDispfbWidthShift = 9, kDispfbPsmShift = 15, kDispfbXShift = 32, kDispfbYShift = 43;
constexpr uint64_t kDispfbCoordMask = 0x7FF;
// The bits of the DISPLAY fields.
constexpr int kDisplayMagHShift = 23, kDisplayMagVShift = 27, kDisplayWidthShift = 32,
              kDisplayHeightShift = 44;
constexpr uint64_t kDisplayMagHMask = 15, kDisplayMagVMask = 3, kDisplayWidthMask = 0xFFF,
                   kDisplayHeightMask = 0x7FF;
// The bits of the scissor height and of SMODE2 interlace.
constexpr int kScissorYMaxShift = 48;
constexpr uint64_t kScissorMask = 0x7FF;
constexpr uint64_t kSmode2Interlace = 1;
// A field buffer is half a frame. The scissor of a field is at least this tall, and at most the
// frame height plus this slack.
constexpr int kFieldMinScissor = 64, kFieldScissorSlack = 2;
// The blocks of local memory one FRAME or DISPFB page number stands for.
constexpr uint32_t kBlocksPerPage = 32;

// No frame buffer base seen yet, which every real base is below.
constexpr uint32_t kNoFbpSeen = 0xFFFFFFFFu;

// The lowest frame buffer base seen while the parity of a buffer was unknown.
uint32_t g_min_fbp = kNoFbpSeen;

/** Picks the parity of the field that a buffer holds: the half pixel parity its draws recorded, or
 * the order of the buffer bases when no draw said. */
int field_parity(uint32_t fbp) {
    const int recorded =
        g_fbp_field_init ? g_fbp_field[(fbp / kBlocksPerPage) & kDispfbBaseMask] : -1;
    if (recorded >= 0) {
        return recorded;
    }
    g_min_fbp = std::min(g_min_fbp, fbp);
    return fbp == g_min_fbp ? 0 : 1;
}
} // namespace

/** Decodes the display registers and returns false when no display circuit is on or the size is not
 * one the GS can address. A game that draws one field of half the height into two buffers in turn
 * is shown as one frame of the two fields, and the decode names the field this buffer holds. */
bool gs_display_decode(dfs::renderer::GsDisplay &out) {
    const bool en1 = gs_pmode & 1, en2 = (gs_pmode >> 1) & 1;
    const int first_only = en1 ? 0 : -1;
    const int ci = en2 ? 1 : first_only;
    if (ci < 0) {
        return false;
    }
    const uint64_t fb = gs_dispfb[ci], dp = gs_display[ci];
    const uint32_t fbp = static_cast<uint32_t>(fb & kDispfbBaseMask) * kBlocksPerPage;
    const uint32_t fbw = static_cast<uint32_t>((fb >> kDispfbWidthShift) & kDispfbWidthMask);
    const int psm = static_cast<int>((fb >> kDispfbPsmShift) & kDispfbPsmMask);
    const int dbx = static_cast<int>((fb >> kDispfbXShift) & kDispfbCoordMask),
              dby = static_cast<int>((fb >> kDispfbYShift) & kDispfbCoordMask);
    const int magh = static_cast<int>((dp >> kDisplayMagHShift) & kDisplayMagHMask),
              magv = static_cast<int>((dp >> kDisplayMagVShift) & kDisplayMagVMask),
              dw = static_cast<int>((dp >> kDisplayWidthShift) & kDisplayWidthMask),
              dh = static_cast<int>((dp >> kDisplayHeightShift) & kDisplayHeightMask);
    const int w = (dw + 1) / (magh + 1), h = (dh + 1) / (magv + 1);
    const bool empty = w <= 0 || h <= 0;
    const bool oversized = w > kGsCoordSpan || h > kGsCoordSpan;
    if (empty || oversized || !fbw) {
        return false;
    }
    const int scissor_rows =
        std::max(static_cast<int>((REG(R_SCISSOR_1) >> kScissorYMaxShift) & kScissorMask),
                 static_cast<int>((REG(R_SCISSOR_2) >> kScissorYMaxShift) & kScissorMask)) +
        1;
    const bool fields = (gs_smode2 & kSmode2Interlace) &&
                        scissor_rows * 2 <= h + kFieldScissorSlack &&
                        scissor_rows >= kFieldMinScissor;
    const int rows = fields ? h / 2 : h;
    out = {fbp, fbw, psm, dbx, dby, w, rows, fields, fields ? field_parity(fbp) : 0};
    return true;
}
