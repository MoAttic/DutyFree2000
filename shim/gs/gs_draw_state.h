// SPDX-License-Identifier: GPL-3.0-or-later
// The state every part of the GS decode shares: the vertex queue, the CLUT cache, the counters and
// the register and color helpers. Internal to shim/gs.
#pragma once
#include "gs/gs_draw_fields.h"
#include "gs/gs_state.h"
#include "renderer/r_gs_gpu.h"
#include "shim.h"
#include <array>
#include <cstdint>
#include <cstring>

namespace dfs::gs_draw {
// The queue of the primitive being built and the number of vertices in it.
extern dfs::renderer::GsVertex g_q[kMaxVertices];
extern int g_n;
// The CLUT of each context as 0xAABBGGRR words, with the key that says what was loaded.
extern uint32_t g_clut[2][kClutEntries];
extern bool g_clut_valid[2];
extern uint64_t g_clut_key[2];
extern uint64_t g_clut_gen[2];
extern uint64_t g_clut_hash[2];
extern uint32_t g_clut_cbp[2];
// The half pixel parity last drawn into each 512 page frame buffer slot, -1 when unknown.
extern int8_t g_fbp_field[kFbpPages];
extern bool g_fbp_field_init;
// The count of primitives of each PRIM type, which the drawing report prints.
extern uint64_t g_kinds[kPrimTypes];

/** Reads one GS register from the register file. */
inline uint64_t REG(int r) {
    return gs_reg[r];
}

/** The registers of one drawing context, copied once per primitive so a draw reads a stable set. */
struct Ctx {
    uint64_t prim, tex0, tex1, clamp, xyoffset, scissor, alpha, test, frame, zbuf, fba;
    int c;
};
/** Remembers the vertical half pixel parity of the draw offset for the frame buffer page, which the
 * display decode uses to place a field. */
inline void record_fbp_field(const Ctx &c) {
    if (!g_fbp_field_init) {
        std::memset(g_fbp_field, -1, sizeof g_fbp_field);
        g_fbp_field_init = true;
    }
    const uint32_t fbp_page = static_cast<uint32_t>(field_of(c.frame, kFrameFbp));
    const int ofy_frac = static_cast<int>(field_of(c.xyoffset, kOffsetYFrac));
    g_fbp_field[fbp_page] = (ofy_frac >= kHalfPixelFrac) ? 1 : 0;
}
/** Gathers the registers of the given drawing context, 0 or 1. */
inline Ctx context_of(int ctx) {
    Ctx x;
    x.prim = REG(R_PRIM);
    x.c = ctx;
    x.tex0 = REG(x.c ? R_TEX0_2 : R_TEX0_1);
    x.tex1 = REG(x.c ? R_TEX1_2 : R_TEX1_1);
    x.clamp = REG(x.c ? R_CLAMP_2 : R_CLAMP_1);
    x.xyoffset = REG(x.c ? R_XYOFFSET_2 : R_XYOFFSET_1);
    x.scissor = REG(x.c ? R_SCISSOR_2 : R_SCISSOR_1);
    x.alpha = REG(x.c ? R_ALPHA_2 : R_ALPHA_1);
    x.test = REG(x.c ? R_TEST_2 : R_TEST_1);
    x.frame = REG(x.c ? R_FRAME_2 : R_FRAME_1);
    x.zbuf = REG(x.c ? R_ZBUF_2 : R_ZBUF_1);
    x.fba = REG(x.c ? R_FBA_2 : R_FBA_1);
    return x;
}
/** Gathers the registers of the context the current PRIM selects. */
inline Ctx context() {
    return context_of(static_cast<int>(field_of(REG(R_PRIM), kPrimContext)));
}

/** Widens a 5 bit channel to 8 bits by repeating its top bits. */
inline uint32_t expand5(uint32_t v) {
    return (v << kExpandShift) | (v >> 2);
}
/** Converts a pixel of a memory format to RGBA with red in the low byte. */
inline uint32_t to_rgba(int psm, uint32_t v) {
    switch (psm) {
    case PSMCT32:
        return v;
    case PSMCT24:
        return (v & kRgbMask) | kOpaqueAlpha;
    case PSMCT16:
    case PSMCT16S:
        return expand5(v & kNarrowMask) |
               expand5((v >> kNarrowGreenShift) & kNarrowMask) << kGreenShift |
               expand5((v >> kNarrowBlueShift) & kNarrowMask) << kBlueShift |
               ((v >> kNarrowAlphaShift) & 1 ? kOpaqueAlpha : 0);
    default:
        break;
    }
    return v;
}
/** Packs an RGBA pixel into the given memory format. */
inline uint32_t from_rgba(int psm, uint32_t c) {
    switch (psm) {
    case PSMCT32:
        return c;
    case PSMCT24:
        return c & kRgbMask;
    case PSMCT16:
    case PSMCT16S:
        return ((c & kByteMask) >> kExpandShift) |
               (((c >> kGreenShift) & kByteMask) >> kExpandShift) << kNarrowGreenShift |
               (((c >> kBlueShift) & kByteMask) >> kExpandShift) << kNarrowBlueShift |
               ((c >> kAlphaTopBit) & 1) << kNarrowAlphaShift;
    default:
        break;
    }
    return c;
}

/** Loads the palette of an indexed texture from local memory into the CLUT cache of a context. The
 * load is skipped when the key and the memory generation match the cached ones. */
void load_clut(int c, uint64_t tex0);
} // namespace dfs::gs_draw
