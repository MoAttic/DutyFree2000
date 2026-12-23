// SPDX-License-Identifier: GPL-3.0-or-later
// The packet id seam. A native draw registered with the renderer is placed in the GIF stream as an
// A+D write of its id to the register R_NATIVE_DRAW. The write hands the id, the decoded target and
// the pixel state of the current context to the renderer bridge, which records the quads or the
// mesh into the same target the guest draws use. Native and guest draws land in packet order and a
// replay of the packets draws the same frame again. An id that was released draws nothing.
#include "gs/gs_draw_setup.h"
#include "renderer/r_gs_gpu.h"
#include <cstdint>

uint64_t gs_native_draws;

/** Hands one native draw id to the bridge with the target of the current drawing context. */
void draw_native_id(uint64_t id) {
    const dfs::gs_draw::Target target =
        dfs::gs_draw::make_target(dfs::gs_draw::context(), false, false, false);
    if (target.frame.sx1 < target.frame.sx0 || target.frame.sy1 < target.frame.sy0) {
        return;
    }
    ++gs_native_draws;
    dfs::renderer::gs_gpu_native_draw(id, target.frame, target.state);
}
