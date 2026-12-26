// SPDX-License-Identifier: GPL-3.0-or-later
// The drawing front end of the GS. It decodes the vertex registers into a vertex queue, forms the
// point, line, triangle and sprite primitives the way the GS kicks them, and hands each one to the
// renderer bridge as a GsDraw with the decoded target, pixel state and texture. The bridge records
// the GPU work. Nothing here writes a pixel.
#include "gs/gs_draw_setup.h"
#include "renderer/r_gs_gpu.h"
#include "renderer/r_public.h"
#include "sys/sys_report.h"
#include <algorithm>
#include <cstdio>
#include <cstring>

using namespace dfs::gs_draw;
namespace renderer = dfs::renderer;

namespace {
/** The PRIM types, in the order of the PRIM register. */
enum PrimType { kPoint, kLine, kLineStrip, kTriangle, kTriangleStrip, kTriangleFan, kSprite };

// Bit positions of the PRIM flags.
constexpr int kPrimGouraud = 3, kPrimTexture = 4, kPrimFog = 5, kPrimBlend = 6, kPrimFst = 8;
// The fixed point scale of the fraction of a UV coordinate.
constexpr float kUvUnit = 16.0f;
// The fixed point scale of the fraction of a vertex coordinate in XYZ.
constexpr float kXyUnit = 16.0f;
// The shift of the fog field of XYZF and FOG.
constexpr int kFogShift = 56;
// The primitive types that have a counter, with the names the report prints.
constexpr const char *kKindNames[kSprite + 1] = {"point",    "line", "strip", "tri",
                                                 "tristrip", "fan",  "sprite"};
// The width of a MTBA mip descriptor in TEX0 write and the count of descriptors it derives.
constexpr int kMipDescriptors = 3;
constexpr int kMipStride = 20;
// The log2 of the smallest texture width MTBA derives for, and of the largest by storage width.
constexpr int kMipMinLog2 = 5;
constexpr int kMipMaxLog2Wide = 9;
constexpr int kMipMaxLog2Narrow = 10;
// The width of the texture a block row covers, as a shift, and the bytes of a block.
constexpr int kTbwUnitShift = 6;
constexpr int kBlockBytes = 256;
constexpr int kBitsPerByte = 8;

/** Gives how many vertices a primitive type needs before it can draw. */
int vertices_needed(int type) {
    if (type == kPoint) {
        return 1;
    }
    if (type == kLine || type == kLineStrip || type == kSprite) {
        return 2;
    }
    return kMaxVertices;
}

/** Maps a PRIM type to the primitive the bridge turns into triangles. */
renderer::GsPrimitive primitive_of(int type) {
    switch (type) {
    case kPoint:
        return renderer::GsPrimitive::Point;
    case kLine:
    case kLineStrip:
        return renderer::GsPrimitive::Line;
    case kSprite:
        return renderer::GsPrimitive::Sprite;
    default:
        return renderer::GsPrimitive::Triangle;
    }
}

/** Reads the vertex a write of XYZ or XYZF kicks, from the position, color and texture registers
 * and the draw offset of the context. */
renderer::GsVertex read_vertex(const Ctx &c, int reg) {
    renderer::GsVertex v;
    const uint64_t xyz = REG(reg);
    const int ofx = static_cast<int>(field_of(c.xyoffset, kOffsetX)),
              ofy = static_cast<int>(field_of(c.xyoffset, kOffsetY));
    v.x = static_cast<float>(static_cast<int>(field_of(xyz, kVertexX)) - ofx) / kXyUnit;
    v.y = static_cast<float>(static_cast<int>(field_of(xyz, kVertexY)) - ofy) / kXyUnit;
    const bool zf = (reg == R_XYZF2 || reg == R_XYZF3);
    v.z = static_cast<uint32_t>(field_of(xyz, zf ? kVertexZf : kVertexZ));
    v.f = zf ? static_cast<float>(xyz >> kFogShift) : static_cast<float>(REG(R_FOG) >> kFogShift);
    const uint64_t rg = REG(R_RGBAQ);
    v.r = static_cast<float>(field_of(rg, kColorR));
    v.g = static_cast<float>(field_of(rg, kColorG));
    v.b = static_cast<float>(field_of(rg, kColorB));
    v.a = static_cast<float>(field_of(rg, kColorA));
    const uint32_t qb = static_cast<uint32_t>(field_of(rg, kColorQ));
    std::memcpy(&v.q, &qb, sizeof qb);
    v.uv = (c.prim >> kPrimFst) & 1;
    if (v.uv) {
        const uint64_t uv = REG(R_UV);
        v.s = static_cast<float>(field_of(uv, kUvU)) / kUvUnit;
        v.t = static_cast<float>(field_of(uv, kUvV)) / kUvUnit;
        v.q = 1.0f;
    } else {
        const uint64_t st = REG(R_ST);
        const uint32_t sb = static_cast<uint32_t>(field_of(st, kStS)),
                       tb = static_cast<uint32_t>(field_of(st, kStT));
        std::memcpy(&v.s, &sb, sizeof sb);
        std::memcpy(&v.t, &tb, sizeof tb);
    }
    return v;
}

/** Pushes a vertex into the queue of the primitive being built. A full queue of a strip or a fan
 * shifts, and a full queue of any other type starts over. */
void queue_vertex(int type, const renderer::GsVertex &v) {
    if (g_n < vertices_needed(type)) {
        g_q[g_n++] = v;
        return;
    }
    if (type == kLineStrip) {
        g_q[0] = g_q[1];
        g_q[1] = v;
    } else if (type == kTriangleStrip) {
        g_q[0] = g_q[1];
        g_q[1] = g_q[2];
        g_q[2] = v;
    } else if (type == kTriangleFan) {
        g_q[1] = g_q[2];
        g_q[2] = v;
    } else {
        g_n = 0;
        g_q[g_n++] = v;
    }
}

/** Copies the lifted texture of a draw into the form the bridge takes. */
renderer::GsTexture texture_of(const Target &T) {
    renderer::GsTexture x{};
    x.enabled = T.tme;
    if (!T.tme) {
        return x;
    }
    const Tex &t = T.tex;
    const TexLevel &base = t.levels[0];
    x.psm = t.psm;
    x.wms = t.wms;
    x.wmt = t.wmt;
    x.tfx = t.tfx;
    x.min_filter = t.min_filter;
    x.max_level = t.max_level;
    x.minu = base.minu;
    x.maxu = base.maxu;
    x.minv = base.minv;
    x.maxv = base.maxv;
    x.tcc = t.tcc;
    x.mag_linear = t.mag_linear;
    x.lod_bias = t.lod_bias;
    for (int i = 0; i <= t.max_level; ++i) {
        x.levels[i] = t.levels[i].handle;
    }
    for (int i = t.max_level + 1; i < kMipLevels; ++i) {
        x.levels[i] = renderer::kNoTexture;
    }
    x.tbp = base.tbp;
    x.tbw = base.tbw;
    x.width = base.w;
    x.height = base.h;
    return x;
}

/** Hands the primitive in the queue to the bridge with the target and texture of its context. */
void emit_primitive(const Ctx &c, int type) {
    const bool tme = (c.prim >> kPrimTexture) & 1, abe = (c.prim >> kPrimBlend) & 1,
               fge = (c.prim >> kPrimFog) & 1;
    if (tme && !g_clut_valid[c.c]) {
        load_clut(c.c, c.tex0);
    }
    const Target T = make_target(c, tme, abe, fge);
    renderer::GsDraw draw{};
    draw.kind = primitive_of(type);
    draw.vertex_count = vertices_needed(type);
    std::copy_n(g_q, draw.vertex_count, draw.vertices);
    draw.gouraud = (c.prim >> kPrimGouraud) & 1;
    draw.target = T.frame;
    draw.state = T.state;
    draw.texture = texture_of(T);
    renderer::gs_gpu_draw(draw);
}
} // namespace

/** Drops the queued vertices when a new primitive type is written. */
void draw_prim_changed() {
    g_n = 0;
}

/** Queues a vertex built from the current registers and emits the primitive when the queue is full
 * and the write kicks. */
void draw_vertex_kick(int reg, bool kick) {
    const Ctx c = context();
    const int type = static_cast<int>(field_of(c.prim, kPrimType));
    queue_vertex(type, read_vertex(c, reg));
    if (g_n < vertices_needed(type) || !kick) {
        return;
    }
    record_fbp_field(c);
    ++gs_prims_drawn;
    ++g_kinds[type];
    gs_prim_kinds[type]++;
    if (type > kSprite) { // the reserved type draws nothing
        g_n = 0;
        return;
    }
    emit_primitive(c, type);
    const bool strip = type == kLineStrip || type == kTriangleStrip || type == kTriangleFan;
    if (!strip) {
        g_n = 0;
    }
}

/** Derives the mip descriptors and loads the CLUT when TEX0 is written with a load mode. */
void draw_tex0_written(int ctx, uint64_t tex0) {
    const int psm = static_cast<int>(field_of(tex0, kTex0Psm));
    const int tw = static_cast<int>(field_of(tex0, kTex0Tw));
    // MTBA writes the first three mip descriptors on a TEX0 write.
    // The GS uses the base texture width for both axes of the allocation.
    const int storage_bits = (psm == PSMT8H || psm == PSMT4HL || psm == PSMT4HH)
                                 ? kWordBits
                                 : static_cast<int>(gs_psm_bits(psm));
    const auto widest = storage_bits == kWordBits ? kMipMaxLog2Wide : kMipMaxLog2Narrow;
    const bool mipped = (psm & kPsmDepthBits) != kPsmDepthBits && tw >= kMipMinLog2 && tw <= widest;
    if (field_of(REG(ctx ? R_TEX1_2 : R_TEX1_1), kTex1Mtba) && mipped) {
        const uint32_t width = 1u << tw;
        uint32_t bp = static_cast<uint32_t>(field_of(tex0, kTex0Tbp)),
                 bw = std::max(1u, width >> kTbwUnitShift);
        uint32_t blocks =
            width * width * static_cast<uint32_t>(storage_bits) / (kBitsPerByte * kBlockBytes);
        uint64_t mip = 0;
        for (int level = 0; level < kMipDescriptors; ++level) {
            bp = (bp + blocks) & kTbpMask;
            bw = std::max(1u, bw >> 1);
            mip |= uint64_t(bp | (bw << kTex0Tbw.shift)) << (level * kMipStride);
            blocks = std::max(1u, blocks >> 2);
        }
        gs_reg[ctx ? R_MIPTBP1_2 : R_MIPTBP1_1] = mip;
    }
    int cld = static_cast<int>(field_of(tex0, kTex0Cld));
    if (cld == 0) {
        return;
    }
    load_clut(ctx, tex0);
}

/** Prints the drawing counters and the counters of the renderer bridge. */
void draw_report(FILE *f) {
    dfs_write_text(f, "draw: prims by type");
    for (int kind = kPoint; kind <= kSprite; ++kind) {
        dfs_write_text(f, " %s %llu", kKindNames[kind], (unsigned long long)g_kinds[kind]);
    }
    dfs_write_text(f, ", frames captured %llu\n", (unsigned long long)renderer::captured());
    renderer::gs_gpu_report(f);
}
