// SPDX-License-Identifier: GPL-3.0-or-later
/** The menu backdrop: a moving purple and teal mist over the whole output, shaded on the corners of
 *  a fine mesh, with the menu picture of the guest laid over it. The mist is one continuous
 * function of place and time, so no output size or shape has a seam, a border or a stretched
 * texture. */
#pragma once
#include "sys_gpu.h"
#include <cstdint>
#include <vector>

namespace dfs::sys {
/** The time after which the mist repeats, in milliseconds. */
inline constexpr uint32_t kMistLoopMs = 2048000;
/** The target and the two field textures of the composed picture. The GS counts its names up from
 *  one and never reaches these. */
inline constexpr uint32_t kBackdropTarget = 0xFFFF0001u;
inline constexpr uint32_t kBackdropField = 0xFFFF0001u;
inline constexpr uint32_t kBackdropOtherField = 0xFFFF0002u;

/** What one device holds for the composed picture. Its owner keeps it as long as the device, and
 *  shows through it, since only it can show a display with a backdrop. */
class BackdropCache {
  public:
    /** Shows a display in an output as gpu_show does, with the backdrop the presentation asks. */
    void show(const MoTechGpuApi &device, const GpuDisplay &display, Size output,
              Presentation placement, const OverlayFrame *overlay);

    /** Composes the mist, and over it the menu picture when the backdrop lies behind one, into the
     *  backdrop target. The source of the display is the part of its target to show. Returns the
     *  size composed. */
    Size compose(const MoTechGpuApi &device, const GpuDisplay &display, Size output,
                 Presentation placement);

  private:
    Size target_{0, 0}; /**< The size of the target, zero before it exists. */
};

/** The mist that covers a size in pixels at a time, as triangles in target space. */
std::vector<MoTechGpuVertex> mist_mesh(Size size, uint32_t ms);

/** The part of a widescreen picture that holds the 4 by 3 menu. The game narrows its 2D drawing
 *  into the middle of a wider picture, and what spills past it is cut away. */
Rect menu_part(Rect source, Size placed);

/** Moves an overlay laid out for the placed picture to the same place on the whole output. */
OverlayFrame on_output(const OverlayFrame &overlay, Rect placed, Size output);
} // namespace dfs::sys
