// SPDX-License-Identifier: GPL-3.0-or-later
/** The options menu and the frame counter as native Quad batches. Textures and materials register
 *  once through the renderer registry, the letters of the disc included, and each ordered run of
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
    /** Registers the button prompt atlas, and false when it cannot be used. */
    bool use_icons(std::span<const uint32_t> texels, sys::Size size) override;
    /** Says whether a prompt atlas is registered. */
    bool icons_ready() const override;
    /** Cuts the quads that follow to the rectangle, or removes the cut with null. */
    void clip(const sys::Rect *rect) override;
    /** Adds a solid rectangle of a 0xRRGGBBAA color. */
    void fill(sys::Rect rect, uint32_t rgba) override;
    /** Adds one letter or arrow cut from the distance field, which registers with the first one. */
    void shape(const sys::MenuRect &source, const sys::MenuRect &dest, uint32_t rgba) override;
    /** Adds a part of a picture, which registers with its first use. */
    void picture(const sys::MenuImage &image, const sys::MenuRect &source, sys::Rect dest,
                 uint32_t rgba) override;
    /** Adds one button prompt cut from the icon atlas. */
    void icon(sys::Rect source, sys::Rect dest, uint32_t rgba) override;

    /** Counts the quads collected so far. */
    size_t quad_count() const;
    /** Submits each ordered run of quads as one draw and returns the draw ids in order. The sink
     *  is empty afterwards. */
    std::vector<uint64_t> submit();
    /** Submits the quads and returns the overlay of everything collected, in draw order. The sink
     *  is empty afterwards. */
    sys::OverlayFrame compose();

  private:
    /** One ordered run of quads that share a material. */
    struct Run {
        MaterialHandle material;
        std::vector<Quad> quads;
    };
    /** Adds one quad of a material, cut to the clip when one is set. The source is in texels. */
    void add(MaterialHandle material, const sys::MenuRect &dest, const sys::MenuRect &source,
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
    std::optional<DrawnCursor> cursor;
    uint64_t presented; /**< Displays the presenter has swapped, which the counter measures. */
    float safe_percent = 0.0f;              /**< The HUD safe zone of the player. */
    const SupportScreen *support = nullptr; /**< The support screen while it is up. */
    MoTechConsole *console = nullptr; /**< The console, drawn while open and no screen is up. */
};

/** Builds the overlay for this frame: the support screen while it is up, else the options menu
 *  when it is open, else the frame counter
 *  during gameplay, else an empty frame. An open console lies over the counter or the empty frame.
 *  Draws older than two calls are released, so storage follows what is on screen. */
sys::OverlayFrame build_overlay(OptionsMenu *menu, const OverlayRequest &request);
} // namespace dfs::renderer
