// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "sys/sys_public.h"
#include "ui_archive.h"
#include "ui_button_icons.h"
#include "ui_font.h"
#include "ui_options.h"
#include <span>

namespace dfs::ui {
// Where the menu and the HUD put what they draw: ordered rectangles in the pixels of the output,
// with no pixel composition. The renderer implements it as native Quad batches over the registry.
class QuadSink {
  public:
    virtual ~QuadSink() = default;
    // Registers the canonical font atlas for the glyphs that follow. Equal content registers once.
    // False when the atlas cannot be used.
    virtual bool use_font(const GameFont &font) = 0;
    // Registers the button prompt atlas, 0xAABBGGRR texels. False when it cannot be used.
    virtual bool use_icons(std::span<const uint32_t> texels, dfs::sys::Size size) = 0;
    virtual bool icons_ready() const = 0;
    // Quads that follow are cut to the rectangle. Null removes the cut.
    virtual void clip(const dfs::sys::Rect *rect) = 0;
    // Color is 0xRRGGBBAA.
    virtual void fill(dfs::sys::Rect rect, uint32_t rgba) = 0;
    virtual void glyph(dfs::sys::Rect source, dfs::sys::Rect dest, uint32_t rgba) = 0;
    virtual void icon(dfs::sys::Rect source, dfs::sys::Rect dest) = 0;
};
} // namespace dfs::ui

struct MenuRenderer {
    dfs::ui::QuadSink &sink;
    int measure_text(int scale, std::string_view text);
    void text(int x, int y, int scale, std::string_view text, uint32_t color);
    void fps_hud(dfs::sys::Size viewport, uint32_t rate);
    void draw(OptionsMenu &menu, const MenuLayout &layout, InputFamily family,
              std::optional<MenuPoint> cursor);

  private:
    void draw_canonical(int x, int y, float sx, float sy, std::string_view text, uint32_t color);
    void prompts(InputFamily family, int x, int y, int scale, uint32_t color);
};

#ifdef TS_WITH_SDL
namespace dfs::ui {
void attach(OptionsMenu &menu, OptionsSettings &store);
void pump(OptionsContext context);
void wait(OptionsContext context);
void suppress();
InputFamily family();
std::optional<MenuPoint> cursor(const MenuLayout &layout);
} // namespace dfs::ui
#endif
