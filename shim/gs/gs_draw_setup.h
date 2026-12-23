// SPDX-License-Identifier: GPL-3.0-or-later
// The target and texture setup, the texel lift and the three raster entry points,
// internal to shim/gs.
#pragma once
#include "gs/gs_draw_target.h"
#include "renderer/r_native.h"

namespace dfs::gs_draw {
/** Decodes one texture level into linear texels and registers them, or reuses the cached lift while
 * its pages are unchanged. */
dfs::renderer::TextureHandle lift_level(const Tex &t, const TexLevel &l, const uint32_t *&texels);
/** Points every level of a texture at its lift. One level that cannot lift leaves the whole texture
 * on the guest path, so a draw never mixes the two across mip levels. */
void lift_tex(Tex &t);
/** Stamps the pages a draw can write, the frame and depth buffers under the primitive and the
 * scissor, before the draw runs. A texture on those pages is stale from here, and a draw never
 * samples a lift of its own target. */
void note_draw_writes(const Ctx &c);
/** Decodes the registers of a context into the target of a draw and loads the texture state when
 * the draw is textured. */
Target make_target(const Ctx &c, bool tme, bool abe, bool fge);
/** Decodes TEX0, TEX1, CLAMP, MIPTBP and TEXA into the texture state of a draw. */
void setup_tex(Tex &t, const Ctx &c);
/** Rasterizes one triangle with gouraud shading, perspective texture, depth and blend, through the
 * modulated span path when the state allows it. */
void draw_triangle(const Ctx &c, const Vtx &v0, const Vtx &v1, const Vtx &v2, bool gouraud,
                   bool tme, bool abe, bool fge);
/** Draws one sprite through the flat fill, the 16 bit blend, the cached tap and the general shade
 * paths. */
void draw_sprite(const Ctx &c, const Vtx &a, const Vtx &b, bool tme, bool abe, bool fge);
} // namespace dfs::gs_draw
