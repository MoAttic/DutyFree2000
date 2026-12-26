// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "sys/sys_motech.h"
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

/** The pages of the options menu. Add a page as one new line so merges stay clean. */
enum class Page {
    Root,
    Video,
    Sound,
    Controls,
    Players,
    Gamepad,
    Mouse,
    Keyboard,
    Buttons,
    Game,
    Cheats,
    Developer
};
/** A menu navigation request, from a key, a pad button or a pointer click. */
enum class OptionsKey { None, Up, Down, Left, Right, Confirm, Back };

/** One row of the menu as it is drawn: its label, its value text and what the pointer may do. */
struct OptionsRow {
    std::string label, value;
    bool enabled = true, adjustable = false;
    /** The fill of a slider in percent, or below zero for a row that has none. */
    int level = -1;
    /** Why a disabled row cannot be changed, for the help line. */
    std::string why{};
};
/** What the pointer needs of a menu: its rows, a way to focus a row and a way to step it. */
struct PointerMenu {
    /** The rows now on the page. */
    virtual std::vector<OptionsRow> rows() = 0;
    /** Moves the selection to a row. */
    virtual void focus(size_t row) = 0;
    /** Applies a navigation request to the selected row or page. */
    virtual void step(OptionsKey key) = 0;
    virtual ~PointerMenu() = default;
};

/** Where the menu panel sits in the output, in output pixels, and the pixels of one menu unit. */
struct MenuViewport {
    MoTechViewportRect clip;
    int width, height, zoom;
    bool operator==(const MenuViewport &other) const;
};

/** The placement of the menu rows inside a viewport, in output pixels. */
struct MenuLayout {
    MenuViewport view;
    int margin, left, top, line, visible, first;
    /** The top of the prompt footer, and the width of its Back prompt, 0 where there is none. */
    int footer, back_width;
    /** The output pixel under a window point, or nothing when it falls outside the panel. */
    std::optional<MoTechPointerPoint> map(MoTechPointerPoint window, int window_width,
                                          int window_height) const;
    /** The boxes the pointer can hit: one for each visible row, and over it one for the value of a
     *  row that can be adjusted. The last box is the Back prompt, when the layout has one. */
    std::vector<MoTechPointerBox> boxes(const std::vector<OptionsRow> &rows) const;
    /** The left edge of the value column. */
    int value_left() const;
    /** The right edge of the value column. */
    int value_right() const;
};
/** The reference output the menu zoom is measured against, in output pixels. */
constexpr int menu_reference_width = 340, menu_reference_height = 220;
/** The zoombox size in zoom units, sized to its question, its two answers and the prompts. */
constexpr int menu_box_width = 192, menu_box_height = 70;
/** Lays out the rows of a page, or of the zoombox over it, in an output of the given size. The page
 *  is a centred column no wider than 4:3, so no shape of output moves a row to its edges. */
MenuLayout menu_layout(bool boxed, size_t selected, int width, int height);

/** The pointer buttons that act on the menu. */
enum class PointerButton { Left, Right };
/** Turns the MoTech gestures of the mouse into menu focus and steps. */
class MenuPointer {
  public:
    /** Retargets the pointer to a layout and selection. A change cancels a press in flight. */
    void target(const MenuLayout &layout, Page screen, size_t selection, bool blocked);
    /** Drops a press in flight. */
    void cancel();
    /** Hides the pointer and drops a press in flight. */
    void hide();
    /** Shows the pointer and focuses the row under it. */
    void motion(PointerMenu &menu, std::optional<MoTechPointerPoint> point,
                const MenuLayout &layout);
    /** Turns a value on press, confirms a row on release over the row that was pressed, and steps
     *  back on the right button. */
    void button(PointerMenu &menu, PointerButton button, bool down,
                std::optional<MoTechPointerPoint> point, const MenuLayout &layout);
    /** Steps a value row under the pointer or the selection with the wheel. */
    void wheel(PointerMenu &menu, int x, int y, std::optional<MoTechPointerPoint> point,
               const MenuLayout &layout);
    /** True while the pointer is shown. */
    bool visible() const {
        return visible_;
    }

  private:
    MoTechPointerGesture gesture(MoTechPointerEvent event, const std::vector<OptionsRow> &rows,
                                 const MenuLayout &layout);
    void act(PointerMenu &menu, const MoTechPointerGesture &gesture,
             const std::vector<OptionsRow> &rows);

    std::optional<MenuViewport> view_;
    Page screen_ = Page::Root;
    size_t selection_ = 0;
    bool blocked_ = true, visible_ = false;
    MoTechPointerState state_{};
    uint64_t serial_ = 0;
};
