// SPDX-License-Identifier: GPL-3.0-or-later
/** What the GPU draws for a mouse cursor of the menus: the triangles, textures and colors of the
 *  brick and of the crystal shard in the pose, light and outline that the owner chose. Nothing here
 *  makes a pixel. r_cursor.h draws it. Every place is in clip space over a canvas of
 *  kCursorSides.front() pixels. */
#pragma once
#include "level/cursor_models.h"
#include "sys/sys_gpu.h"
#include <vector>

namespace dfs::renderer {
/** How a layer meets what is below it. */
enum class PaintBlend {
    Cover, /**< Replaces it. */
    Over,  /**< Mixes by the vertex alpha. */
    Stain, /**< Mixes by the alpha of the texture times that of the vertex. */
    Add    /**< Adds to it. */
};

/** Triangles that are drawn alike. */
struct PaintLayer {
    /** No texture. */
    static constexpr int kPlain = -1;
    int texture = kPlain; /**< The texture of the painting it reads, or kPlain. */
    PaintBlend blend = PaintBlend::Cover;
    std::vector<MoTechGpuVertex> vertices;
};

/** A side of the model, drawn opaque with depth and laid on the cursor as one sheet. Its colors are
 *  half as bright as they show, which leaves room for highlights past white. */
struct PaintGroup {
    std::vector<PaintLayer> layers;
    float cover = 1.0f; /**< How much of what lies below it hides. */
};

/** A texture of a painting, which always repeats. */
struct PaintTexture {
    sys::MenuImage image;
    bool soften = false; /**< Whether the GPU blurs it a little first. */
};

/** A cursor as the GPU draws it. */
struct CursorPainting {
    std::vector<PaintTexture> textures;
    std::vector<PaintGroup> groups; /**< The far one first. */
    /** The silhouette, whose s and t cover the canvas from its top left. */
    std::vector<MoTechGpuVertex> body;
    std::vector<MoTechGpuVertex> contour; /**< The dark line inside the silhouette. */
    std::vector<MoTechGpuVertex> rim;     /**< The light line of the cursor over a button. */
    std::vector<MoTechGpuVertex> halo;    /**< The halo around that cursor. */
    float lift = 0.0f;                    /**< The part that cursor is brighter by. */
    uint32_t ink = 0;                     /**< The color of a clear texel, 0x00BBGGRR. */
};

/** The shares of the light of half range that the groups are drawn with. */
inline constexpr float kPaintRange = 0.5f;

/** The charged crystal shard with a wide green rim and a dark halo over a button. */
CursorPainting paint_crystal(const df::level::CursorModel &shard);
/** The brick with a green rim over a button. */
CursorPainting paint_brick(const df::level::CursorModel &brick);
} // namespace dfs::renderer
