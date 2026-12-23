// SPDX-License-Identifier: GPL-3.0-or-later
// The decoded target of a draw: the frame and depth buffer layout, the pixel tests and the texture,
// internal to shim/gs.
#pragma once
#include "gs/gs_draw_tex.h"
#include "renderer/r_gs_gpu.h"

namespace dfs::gs_draw {
/** Everything a draw needs from the registers, decoded once: the target and the pixel state the
 * renderer bridge takes, whether the draw is textured and the texture state it lifts from. */
struct Target {
    dfs::renderer::GsTarget frame;
    dfs::renderer::GsPixelState state;
    bool tme;
    Tex tex;
};
} // namespace dfs::gs_draw
