// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "sys/sys_public.h"
#include "ui_archive.h"
#include "ui_button_icons.h"
#include "ui_font.h"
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
    /** Registers the font atlas for the glyphs that follow. Equal content registers once. */
    virtual bool use_font(const GameFont &font) = 0;
    /** Registers the button prompt atlas, 0xAABBGGRR texels. False when it cannot be used. */
    virtual bool use_icons(std::span<const uint32_t> texels, dfs::sys::Size size) = 0;
    /** True once the prompt atlas is registered. */
    virtual bool icons_ready() const = 0;
    /** Cuts the quads that follow to the rectangle. Null removes the cut. */
    virtual void clip(const dfs::sys::Rect *rect) = 0;
    /** Queues a solid rectangle. Color is 0xRRGGBBAA. */
    virtual void fill(dfs::sys::Rect rect, uint32_t rgba) = 0;
    /** Queues one font glyph from the atlas source rectangle to the destination. */
    virtual void glyph(dfs::sys::Rect source, dfs::sys::Rect dest, uint32_t rgba) = 0;
    /** Queues one prompt icon from the icon atlas source rectangle to the destination. */
    virtual void icon(dfs::sys::Rect source, dfs::sys::Rect dest) = 0;
};
} // namespace dfs::ui

/** Draws the options menu, its prompts and the frame rate counter into a quad sink. */
struct MenuRenderer {
    dfs::ui::QuadSink &sink;
    /** The width in pixels a string takes at a menu scale. */
    int measure_text(int scale, std::string_view text);
    /** Draws a string with its top left corner at a point. */
    void text(int x, int y, int scale, std::string_view text, uint32_t color);
    /** Draws the frame rate counter in the top left of the output. Zero draws nothing. */
    void fps_hud(dfs::sys::Size viewport, uint32_t rate);
    /** Draws the menu panel, its rows, the footer and the cursor when one is given. */
    void draw(OptionsMenu &menu, const MenuLayout &layout, MoTechPromptFamily family,
              std::optional<MoTechPointerPoint> cursor);

  private:
    /** Where a canonical string starts and the horizontal and vertical scale of its glyphs. */
    struct GlyphPlace {
        int x;
        int y;
        float sx;
        float sy;
    };
    /** Draws a string with the canonical font at a place and a glyph scale. */
    void draw_canonical(GlyphPlace place, std::string_view text, uint32_t color);
    /** Draws the move, confirm and back prompts for an input family. */
    void prompts(MoTechPromptFamily family, int x, int y, int scale, uint32_t color);
};

#ifdef TS_WITH_SDL
namespace dfs::ui {
/** Binds the menu and its settings store to the host input. */
void attach(OptionsMenu &menu, OptionsSettings &store);
/** Drains the host events without waiting. What the menu leaves goes to the Input plugin, drain
 *  makes the engine hand it to the game, and then the guest pads are written. */
void pump(OptionsContext context, const std::function<void()> &drain);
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
