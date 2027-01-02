// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "sys/sys_overlay.h"
#include "sys/sys_public.h"
#include "ui_archive.h"
#include "ui_button_icons.h"
#include "ui_options.h"
#include "ui_support.h"
#include <span>

extern "C" {
#include <motech/console.h>
}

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
    /** Queues one shape of the distance field of the menu art, a letter or an arrow. The source is
     *  in texels of the field and the destination in pixels. */
    virtual void shape(const dfs::sys::MenuRect &source, const dfs::sys::MenuRect &dest,
                       uint32_t rgba) = 0;
    /** Queues a part of a picture, tinted by the color. The picture must outlive the frame. */
    virtual void picture(const dfs::sys::MenuImage &image, const dfs::sys::MenuRect &source,
                         dfs::sys::Rect dest, uint32_t rgba) = 0;
    /** Queues one prompt icon from the icon atlas source rectangle to the destination. */
    virtual void icon(dfs::sys::Rect source, dfs::sys::Rect dest, uint32_t rgba) = 0;
};
} // namespace dfs::ui

/** The mouse cursor the menu draws: where its tip is in output pixels, and the sheet of its style.
 */
struct DrawnCursor {
    MoTechPointerPoint at;
    const dfs::sys::MenuImage *sheet;
};

/** Where the line of a text starts in output pixels, and the pixels of one unit. */
struct TextAt {
    int x, y;
    float scale;
};

/** Draws the options menu, its Back hint and the frame rate counter into a quad sink. */
struct MenuRenderer {
    dfs::ui::QuadSink &sink;
    /** Draws a text in a font of the disc. */
    void text(dfs::sys::MenuFace face, TextAt at, std::string_view text, uint32_t color);
    /** Draws the frame rate counter in the top left of the output. Zero draws nothing. */
    void fps_hud(dfs::sys::Size viewport, uint32_t rate, float safe_percent);
    /** Draws the backdrop, the tab or its page, any zoombox and the cursor when one is given. */
    void draw(OptionsMenu &menu, const MenuLayout &layout, MoTechPromptFamily family,
              const std::optional<DrawnCursor> &cursor);
    /** Draws the support screen where its swipe stands, over whatever lies behind. */
    void draw_support(const SupportScreen &screen, const MenuLayout &layout);
    /** Draws an open console over the top of the output and tells it how much of its log shows. A
     *  closed console draws nothing. */
    void console(MoTechConsole *shown, dfs::sys::Size viewport, float safe_percent);
};

/** Hands a typed, key or wheel event to an open console: text and the editing keys to its line, Up
 *  and Down to its history, PageUp, PageDown and the wheel to its scrollback. The key of the toggle
 *  edits nothing. */
void console_input(MoTechConsole *console, const dfs::sys::Event &event, int toggle);

#ifdef TS_WITH_SDL
namespace dfs::ui {
/** Binds the menu, its settings store and the console to the host input. While the console is open
 *  it takes the keys and the pointer, and the guest reads nothing. */
void attach(OptionsMenu &menu, OptionsSettings &store, MoTechConsole *console);
/** Drains the host events without waiting. What the menu leaves goes to the Input plugin, drain
 *  makes the engine keep it for the next tick, and that tick writes the guest pads. The mouse is
 *  captured only while playing says a level runs unpaused. */
void pump(OptionsContext context, bool playing, const std::function<void()> &drain);
/** Reads the devices inside a tick, for a picture that is drawn now. What the menu leaves waits in
 *  the Input plugin in its order, every press and release of it, and the engine takes it with the
 *  next pump. So nothing reaches the game early, twice or never. */
void listen(OptionsContext context);
/** Waits for one host event and routes it, or closes the menu when the queue fails. */
void wait(OptionsContext context);
/** Samples the pads as owned by the menu, so the guest reads nothing. */
void suppress();
/** The input family the prompts show. */
MoTechPromptFamily family();
/** The cursor in output pixels, when the menu draws its own. */
std::optional<DrawnCursor> cursor(const MenuLayout &layout);
/** Waits for one host event and hands it to the support screen, or dismisses the screen when the
 *  queue fails. */
void wait(SupportScreen &screen);
} // namespace dfs::ui
#endif
