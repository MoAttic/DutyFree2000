// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "sys/sys_overlay.h"
#include "sys/sys_public.h"
#include "ui_archive.h"
#include "ui_button_icons.h"
#include "ui_options.h"
#include <span>

namespace dfs::ui {
/**
 * Takes what the menu and the HUD draw: ordered rectangles in the pixels of the output, with no
 * pixel composition. The renderer implements it as native Quad batches over the registry.
 */
class QuadSink {
  public:
    virtual ~QuadSink() = default;
    /** Registers the button prompt atlas, 0xAABBGGRR texels. False when it cannot be used. */
    virtual bool use_icons(std::span<const uint32_t> texels, dfs::sys::Size size) = 0;
    /** True once the prompt atlas is registered. */
    virtual bool icons_ready() const = 0;
    /** Cuts the quads that follow to the rectangle. Null removes the cut. */
    virtual void clip(const dfs::sys::Rect *rect) = 0;
    /** Queues a solid rectangle. Color is 0xRRGGBBAA. */
    virtual void fill(dfs::sys::Rect rect, uint32_t rgba) = 0;
    /** Queues one glyph of the MoTech font as its layout placed it. */
    virtual void glyph(const MoTechFontQuad &quad, uint32_t rgba) = 0;
    /** Queues one prompt icon from the icon atlas source rectangle to the destination. */
    virtual void icon(dfs::sys::Rect source, dfs::sys::Rect dest) = 0;
    /** Queues untextured triangles whose color runs between their corners, in draw order with the
     *  quads. They are not cut, so no cut may be set. */
    virtual void mesh(std::span<const MoTechGpuOverlayVertex> vertices,
                      std::span<const uint32_t> indices, MoTechGpuOverlayBlend blend) = 0;
};
} // namespace dfs::ui

/** Draws the options menu, its prompts and the frame rate counter into a quad sink. */
struct MenuRenderer {
    dfs::ui::QuadSink &sink;
    /** The width in pixels a row text takes at a menu scale, in pixels per unit. */
    int measure_text(float scale, std::string_view text);
    /** Draws a row text with its top left corner at a point. */
    void text(int x, int y, float scale, std::string_view text, uint32_t color);
    /** Draws the frame rate counter in the top left of the output. Zero draws nothing. */
    void fps_hud(dfs::sys::Size viewport, uint32_t rate, float safe_percent);
    /** Draws the backdrop, the page, its footer, any zoombox and the cursor when one is
     *  given. */
    void draw(OptionsMenu &menu, const MenuLayout &layout, MoTechPromptFamily family,
              std::optional<MoTechPointerPoint> cursor);

  private:
    /** Draws a string whose line starts at a top edge, at an em size in pixels. */
    void draw_text(MoTechPointerPoint top_left, float em, std::string_view text, uint32_t color);
    /** Draws the back and select prompts, each with its word, for an input family. */
    void prompts(MoTechPromptFamily family, const MenuLayout &layout);
};

#ifdef TS_WITH_SDL
namespace dfs::ui {
/** Binds the menu and its settings store to the host input. */
void attach(OptionsMenu &menu, OptionsSettings &store);
/** Drains the host events without waiting. What the menu leaves goes to the Input plugin, drain
 *  makes the engine keep it for the next tick, and that tick writes the guest pads. The mouse is
 *  captured only while playing says a level runs unpaused. */
void pump(OptionsContext context, bool playing, const std::function<void()> &drain);
/** Waits for one host event and routes it, or closes the menu when the queue fails. */
void wait(OptionsContext context);
/** Samples the pads as owned by the menu, so the guest reads nothing. */
void suppress();
/** The input family the prompts show. */
MoTechPromptFamily family();
/** The cursor position in output pixels, when the menu draws its own cursor. */
std::optional<MoTechPointerPoint> cursor(const MenuLayout &layout);
} // namespace dfs::ui
#endif
