// SPDX-License-Identifier: GPL-3.0-or-later
// The target and texture setup and the texel lift, internal to shim/gs.
#pragma once
#include "gs/gs_draw_target.h"

namespace dfs::gs_draw {
/** Decodes one texture level into linear texels and registers them, or reuses the cached lift while
 * its pages are unchanged. Gives the registry's no texture handle for a level that cannot lift,
 * which includes pages a live GPU target owns. */
dfs::renderer::TextureHandle lift_level(const Tex &t, const TexLevel &l);
/** Points every level of a texture at its lift, from level zero up to the first level that cannot
 * lift. A texture whose level zero cannot lift is sampled by the bridge from the target that owns
 * its pages. */
void lift_tex(Tex &t);
/** Decodes the registers of a context into the target of a draw and loads the texture state when
 * the draw is textured. */
Target make_target(const Ctx &c, bool tme, bool abe, bool fge);
/** Decodes TEX0, TEX1, CLAMP, MIPTBP and TEXA into the texture state of a draw. */
void setup_tex(Tex &t, const Ctx &c);
} // namespace dfs::gs_draw
