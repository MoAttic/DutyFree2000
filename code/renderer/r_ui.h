// SPDX-License-Identifier: GPL-3.0-or-later
/** The options menu and the frame counter as native Quad batches. Textures and materials register
 *  once through the renderer registry, the canonical font atlas included, and each ordered run of
 *  quads is submitted as one draw. The presentation layer then draws the runs on the GPU, so a
 * frame with an overlay composes no pixels on the CPU. */
#pragma once
#include "r_native.h"
#include "r_public.h"
#include "sys/sys_overlay.h"
#include "ui/ui_public.h"
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace dfs::renderer {
/** Collects the quads the menu renderer draws and submits them to the registry as ordered runs. */
class NativeQuadSink final : public ui::QuadSink {
  public:
    /** Starts an empty sink whose design space is the output the layout is computed for, in pixels
     *  from the top left. */
    explicit NativeQuadSink(sys::Size design) : design_(design) {}
    /** Registers the canonical font atlas for the glyphs that follow. */
    bool use_font(const ui::GameFont &font) override;
    /** Registers the button prompt atlas, and false when it cannot be used. */
    bool use_icons(std::span<const uint32_t> texels, sys::Size size) override;
    /** Says whether a prompt atlas is registered. */
    bool icons_ready() const override;
    /** Cuts the quads that follow to the rectangle, or removes the cut with null. */
    void clip(const sys::Rect *rect) override;
    /** Adds a solid rectangle of a 0xRRGGBBAA color. */
    void fill(sys::Rect rect, uint32_t rgba) override;
    /** Adds one glyph cut from the font atlas. */
    void glyph(sys::Rect source, sys::Rect dest, uint32_t rgba) override;
    /** Adds one button prompt cut from the icon atlas. */
    void icon(sys::Rect source, sys::Rect dest) override;

    /** Counts the quads collected so far. */
    size_t quad_count() const;
    /** Submits each ordered run as one draw and returns the draw ids in order. The sink is empty
     *  afterwards. */
    std::vector<uint64_t> submit();

  private:
    /** One ordered run of quads that share a material. */
    struct Run {
        MaterialHandle material;
        std::vector<Quad> quads;
    };
    /** A source rectangle in texels of the material texture. */
    struct Source {
        float x, y, w, h;
    };
    /** Adds one quad of a material, cut to the clip when one is set. */
    void add(MaterialHandle material, sys::Rect dest, const Source &source,
             const float color[sys::kColorChannels]);

    sys::Size design_;
    bool clipped_ = false;
    sys::Rect clip_{};
    std::vector<Run> runs_;
};

/** Turns the submitted draws into the overlay the GPU paths draw. Textures are keyed by registry
 *  epoch and handle, so a device uploads each once. The texels stay owned by the registry. */
sys::OverlayFrame overlay_frame(std::span<const uint64_t> ids, sys::Size design);

/** What the overlay of one frame shows besides the menu: the counter, the screen and the pad. */
struct OverlayRequest {
    bool fps;
    bool in_gameplay;
    sys::Size size;
    MoTechPromptFamily family;
    std::optional<MoTechPointerPoint> cursor;
};

/** Builds the overlay for this frame: the options menu when it is open, else the frame counter
 *  during gameplay, else an empty frame. Draws older than two calls are released, so storage
 * follows what is on screen. */
sys::OverlayFrame build_overlay(OptionsMenu *menu, const OverlayRequest &request);

/** Composites the overlay into a 0xAABBGGRR frame for a host with no GPU device. Returns the quads
 *  that reached a pixel. */
size_t composite_soft(const sys::OverlayFrame &frame, uint32_t *pixels, sys::Size size);
} // namespace dfs::renderer
