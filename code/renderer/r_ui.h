// SPDX-License-Identifier: GPL-3.0-or-later
// The options menu and the frame counter as native Quad batches. Textures and materials register
// once through the renderer registry, the canonical font atlas included, and each ordered run of
// quads is submitted as one draw. The presentation layer then draws the runs on the GPU, so a frame
// with an overlay composes no pixels on the CPU.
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
class NativeQuadSink final : public ui::QuadSink {
  public:
    // The design space is the output the layout is computed for, in pixels from the top left.
    explicit NativeQuadSink(sys::Size design) : design_(design) {}
    bool use_font(const ui::GameFont &font) override;
    bool use_icons(std::span<const uint32_t> texels, sys::Size size) override;
    bool icons_ready() const override;
    void clip(const sys::Rect *rect) override;
    void fill(sys::Rect rect, uint32_t rgba) override;
    void glyph(sys::Rect source, sys::Rect dest, uint32_t rgba) override;
    void icon(sys::Rect source, sys::Rect dest) override;

    size_t quad_count() const;
    // Submits each ordered run as one draw and returns the draw ids in order. The sink is empty
    // afterwards.
    std::vector<uint64_t> submit();

  private:
    struct Run {
        MaterialHandle material;
        std::vector<Quad> quads;
    };
    void add(MaterialHandle material, sys::Rect dest, float sx, float sy, float sw, float sh,
             const float color[4]);

    sys::Size design_;
    bool clipped_ = false;
    sys::Rect clip_{};
    std::vector<Run> runs_;
};

// The submitted draws as the overlay the GPU paths draw. Textures are keyed by registry epoch and
// handle, so a device uploads each once. The texels stay owned by the registry.
sys::OverlayFrame overlay_frame(std::span<const uint64_t> ids, sys::Size design);

// The overlay for this frame: the options menu when it is open, else the frame counter during
// gameplay, else an empty frame. Draws older than two calls are released, so storage follows what
// is on screen.
sys::OverlayFrame build_overlay(OptionsMenu *menu, bool fps, bool in_gameplay, sys::Size size,
                                InputFamily family, std::optional<MenuPoint> cursor);

// The software fallback for a host with no GPU device: rasterizes the overlay into a 0xAABBGGRR
// frame. Returns the quads that reached a pixel.
size_t composite_soft(const sys::OverlayFrame &frame, uint32_t *pixels, sys::Size size);
} // namespace dfs::renderer
