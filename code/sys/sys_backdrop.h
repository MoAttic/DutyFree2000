// SPDX-License-Identifier: GPL-3.0-or-later
/** The menu backdrop: the two rippling cloud layers of the front end drawn over the whole output,
 * with the menu picture of the guest laid over the middle. The layers, their waves and their scroll
 * follow frontfxBgGfx and frontfxBgTick of the console, in the units of its 640 wide picture, so
 * the part around the picture continues the part the guest draws inside it. The textures repeat, so
 * no output size or shape has a seam, a border or a stretched texture. A picture turned on its side
 * can also lie whole on them, where it stands without them. */
#pragma once
#include "sys_gpu.h"
#include <cstdint>
#include <vector>

namespace dfs::sys {
/** The layers of the backdrop. */
inline constexpr size_t kCloudLayers = 2;
/** The target and textures of the composed picture. The GS counts its names up from one and never
 *  reaches these. */
inline constexpr uint32_t kBackdropTarget = 0xFFFF0001u;
inline constexpr uint32_t kBackdropField = 0xFFFF0001u;
inline constexpr uint32_t kBackdropOtherField = 0xFFFF0002u;
inline constexpr uint32_t kBackdropClouds = 0xFFFF0003u;
inline constexpr uint32_t kBackdropCloudsUpper = 0xFFFF0004u;

/** What one device holds for the composed picture. Its owner keeps it as long as the device, and
 *  shows through it, since only it can show a display with a backdrop. */
class BackdropCache {
  public:
    /** Shows a display in an output as gpu_show does, with the backdrop the presentation asks. */
    void show(const MoTechGpuApi &device, const GpuDisplay &display, Size output,
              Presentation placement, const OverlayFrame *overlay);

    /** Composes the clouds, and over them the menu picture when the backdrop lies behind one, into
     *  the backdrop target. The source of the display is the part of its target to show. Returns
     *  the size composed. */
    Size compose(const MoTechGpuApi &device, const GpuDisplay &display, Size output,
                 Presentation placement);

  private:
    Size target_{0, 0};                 /**< The size of the target, zero before it exists. */
    const CloudPair *clouds_ = nullptr; /**< The layers on the device, null before the first. */
};

/** The smoke of a host without a disc: two repeating layers, white with the smoke in their alpha
 *  as on the disc, made once. The colors of the console layers tint them, so the palette is that of
 *  the disc. */
const CloudPair &smoke_layers();

/** Where the waves stand after a time on the host clock in milliseconds, at the speed of the
 *  console, for a menu that no guest draws. */
CloudPhase phase_at(uint64_t ms, int field_height);

/** One cloud layer over a whole size, as triangles in target space. The picture is the rectangle
 *  that the 640 wide console picture covers, and the layer continues past it in the same units. */
std::vector<MoTechGpuVertex> wave_mesh(size_t layer, Size size, Rect picture, const CloudPhase &at,
                                       const CloudTexture &texture);

/** The part of a widescreen picture that holds the 4 by 3 menu. The game narrows its 2D drawing
 *  into the middle of a wider picture, and what spills past it is cut away. */
Rect menu_part(Rect source, Size placed);

/** Moves an overlay laid out for the placed picture to the same place on the whole output. */
OverlayFrame on_output(const OverlayFrame &overlay, Rect placed, Size output);
} // namespace dfs::sys
