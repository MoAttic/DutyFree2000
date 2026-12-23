// SPDX-License-Identifier: GPL-3.0-or-later
// The drawing backend of the GS, stage B. A software rasteriser behind the register file of
// gs.cpp. It draws into the local memory itself, through the page, block and column layout, so
// that image moves, the display read and the read back of the program see what it drew. This file
// builds the vertex queue and dispatches points, lines, strips, triangles, fans and sprites to the
// rasterizers, with gouraud shading, perspective correct texture, the CLUT formats, alpha test,
// depth test, alpha blending, fog, scissor and the frame mask.
#include "gs/gs_draw_setup.h"
#include "gs/gs_draw_shade.h"
#include "renderer/r_public.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

using namespace dfs::gs_draw;

namespace {
/** Draws one line by stepping along its longer axis and shading each pixel. */
void draw_line(const Ctx &c, const Vtx &a, const Vtx &b, bool gouraud, bool tme, bool abe,
               bool fge) {
    Target T = make_target(c, tme, abe, fge);
    float dx = b.x - a.x, dy = b.y - a.y;
    int n = (int)std::ceil(std::max(std::fabs(dx), std::fabs(dy)));
    if (n < 1)
        n = 1;
    for (int i = 0; i <= n; ++i) {
        float k = (float)i / n;
        int x = (int)std::floor(a.x + dx * k), y = (int)std::floor(a.y + dy * k);
        if (!in_scissor(T, x, y))
            continue;
        float r = gouraud ? a.r + (b.r - a.r) * k : b.r, g = gouraud ? a.g + (b.g - a.g) * k : b.g,
              bl = gouraud ? a.b + (b.b - a.b) * k : b.b,
              al = gouraud ? a.a + (b.a - a.a) * k : b.a;
        double zf = (double)a.z + ((double)b.z - (double)a.z) * k;
        put_vertex_pixel(T, Scanline(T, y), x, y, zf < 0 ? 0 : (uint32_t)zf, r, g, bl, al,
                         a.f + (b.f - a.f) * k, a.s + (b.s - a.s) * k, a.t + (b.t - a.t) * k,
                         a.q + (b.q - a.q) * k, b.uv);
    }
}
} // namespace

/** Drops the queued vertices when a new primitive type is written. */
void draw_prim_changed() {
    g_n = 0;
}

/** Queues a vertex built from the current registers and draws the primitive when the queue is full
 * and the write kicks. */
void draw_vertex_kick(int reg, bool kick) {
    Ctx c = context();
    uint64_t xyz = REG(reg);
    Vtx v;
    int ofx = (int)(c.xyoffset & 0xFFFF), ofy = (int)((c.xyoffset >> 32) & 0xFFFF);
    v.x = ((int)(xyz & 0xFFFF) - ofx) / 16.0f;
    v.y = ((int)((xyz >> 16) & 0xFFFF) - ofy) / 16.0f;
    bool zf = (reg == R_XYZF2 || reg == R_XYZF3);
    v.z = zf ? (uint32_t)((xyz >> 32) & 0xFFFFFF) : (uint32_t)(xyz >> 32);
    v.f = zf ? (float)(xyz >> 56) : (float)(REG(R_FOG) >> 56);
    uint64_t rg = REG(R_RGBAQ);
    v.r = (float)(rg & 255);
    v.g = (float)((rg >> 8) & 255);
    v.b = (float)((rg >> 16) & 255);
    v.a = (float)((rg >> 24) & 255);
    uint32_t qb = (uint32_t)(rg >> 32);
    std::memcpy(&v.q, &qb, 4);
    bool fst = (c.prim >> 8) & 1;
    v.uv = fst;
    if (fst) {
        uint64_t uv = REG(R_UV);
        v.s = (float)(uv & 0x3FFF) / 16.0f;
        v.t = (float)((uv >> 16) & 0x3FFF) / 16.0f;
        v.q = 1.0f;
    } else {
        uint64_t st = REG(R_ST);
        uint32_t sb = (uint32_t)st, tb = (uint32_t)(st >> 32);
        std::memcpy(&v.s, &sb, 4);
        std::memcpy(&v.t, &tb, 4);
    }
    int type = (int)(c.prim & 7);
    bool gouraud = (c.prim >> 3) & 1, tme = (c.prim >> 4) & 1, fge = (c.prim >> 5) & 1,
         abe = (c.prim >> 6) & 1;
    // the queue
    int need = (type == 0) ? 1 : (type == 1 || type == 2 || type == 6) ? 2 : 3;
    if (g_n < need)
        g_q[g_n++] = v;
    else { // strips and fans shift
        if (type == 2) {
            g_q[0] = g_q[1];
            g_q[1] = v;
        } else if (type == 4) {
            g_q[0] = g_q[1];
            g_q[1] = g_q[2];
            g_q[2] = v;
        } else if (type == 5) {
            g_q[1] = g_q[2];
            g_q[2] = v;
        } else {
            g_n = 0;
            g_q[g_n++] = v;
        }
    }
    if (g_n < need || !kick)
        return;
    record_fbp_field(c);
    note_draw_writes(c);
    ++gs_prims_drawn;
    ++g_kinds[type];
    gs_prim_kinds[type & 7]++;
    if (tme && g_clut_valid[c.c] == false)
        load_clut(c.c, c.tex0);
    switch (type) {
    case 0: {
        const Target T = make_target(c, tme, abe, fge);
        const Vtx &point = g_q[0];
        int x = (int)std::floor(point.x), y = (int)std::floor(point.y);
        if (in_scissor(T, x, y))
            put_vertex_pixel(T, Scanline(T, y), x, y, point.z, point.r, point.g, point.b, point.a,
                             point.f, point.s, point.t, point.q, point.uv);
        g_n = 0;
        break;
    }
    case 1:
        draw_line(c, g_q[0], g_q[1], gouraud, tme, abe, fge);
        g_n = 0;
        break;
    case 2:
        draw_line(c, g_q[0], g_q[1], gouraud, tme, abe, fge);
        break;
    case 3:
        draw_triangle(c, g_q[0], g_q[1], g_q[2], gouraud, tme, abe, fge);
        g_n = 0;
        break;
    case 4:
    case 5:
        draw_triangle(c, g_q[0], g_q[1], g_q[2], gouraud, tme, abe, fge);
        break;
    case 6:
        draw_sprite(c, g_q[0], g_q[1], tme, abe, fge);
        g_n = 0;
        break;
    default:
        g_n = 0;
        break;
    }
}

/** Derives the mip descriptors and loads the CLUT when TEX0 is written with a load mode. */
void draw_tex0_written(int ctx, uint64_t tex0) {
    const int psm = (tex0 >> 20) & 63;
    const int tw = (tex0 >> 26) & 15;
    // MTBA writes the first three mip descriptors on a TEX0 write.
    // The GS uses the base texture width for both axes of the allocation.
    const int storage_bits =
        (psm == PSMT8H || psm == PSMT4HL || psm == PSMT4HH) ? 32 : gs_psm_bits(psm);
    if ((REG(ctx ? R_TEX1_2 : R_TEX1_1) & (1 << 9)) && (psm & 0x30) != 0x30 && tw >= 5 &&
        tw <= (storage_bits == 32 ? 9 : 10)) {
        const uint32_t width = 1u << tw;
        uint32_t bp = tex0 & 0x3FFF, bw = std::max(1u, width >> 6);
        uint32_t blocks = width * width * storage_bits / (8 * 256);
        uint64_t mip = 0;
        for (int shift = 0; shift < 60; shift += 20) {
            bp = (bp + blocks) & 0x3FFF;
            bw = std::max(1u, bw >> 1);
            mip |= uint64_t(bp | (bw << 14)) << shift;
            blocks = std::max(1u, blocks >> 2);
        }
        gs_reg[ctx ? R_MIPTBP1_2 : R_MIPTBP1_1] = mip;
    }
    int cld = (int)(tex0 >> 61);
    if (cld == 0)
        return;
    load_clut(ctx, tex0);
}

/** Prints the drawing counters. */
void draw_report(FILE *f) {
    std::fprintf(f,
                 "draw: prims by type point %llu line %llu strip %llu tri %llu tristrip %llu fan "
                 "%llu sprite %llu, pixels %llu, texture samples %llu, blended %llu, alpha test "
                 "fails %llu, depth fails %llu, frames captured %llu\n",
                 (unsigned long long)g_kinds[0], (unsigned long long)g_kinds[1],
                 (unsigned long long)g_kinds[2], (unsigned long long)g_kinds[3],
                 (unsigned long long)g_kinds[4], (unsigned long long)g_kinds[5],
                 (unsigned long long)g_kinds[6], (unsigned long long)gs_pixels_drawn,
                 (unsigned long long)g_texture_samples, (unsigned long long)g_blended,
                 (unsigned long long)g_atest_fail, (unsigned long long)g_ztest_fail,
                 (unsigned long long)dfs::renderer::captured());
}
