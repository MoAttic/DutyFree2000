// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

/** The pages of the options menu. Add a page as one new line so merges stay clean. */
enum class Page {
    Root,
    Video,
    Display,
    Graphics,
    Interface,
    Sound,
    Control,
    Assign,
    Configure,
    Gamepad,
    Mouse,
    Keyboard,
    Bindings,
    Game,
    General,
    Hardware,
    Enhanced,
    Cheats,
    EnhancedVideo,
    EnhancedInterface,
    Diagnostics,
    Apply
};
/** A menu navigation request, from a key, a pad button or a pointer click. */
enum class OptionsKey { None, Up, Down, Left, Right, Confirm, Back };

/** One row of the menu as it is drawn: its label, its value text and what the pointer may do. */
struct OptionsRow {
    std::string label, value;
    bool enabled = true, adjustable = false;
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

/** A point in menu or window units. */
struct MenuPoint {
    double x, y;
};
/** A rectangle in menu or window units. */
struct MenuRect {
    double x, y, width, height;
    /** True when a point lies inside the rectangle, its top and left edges included. */
    bool contains(MenuPoint point) const;
    bool operator==(const MenuRect &) const = default;
};

/** The three page families the pointer layout tells apart. */
enum class PointerPage { Game, Options, Controls };
/** The pointer family of a page. Pages not named as game or control pages are options pages. */
PointerPage pointer_page(Page page);

/** Where the menu panel sits in the output and how the window maps onto it. */
struct MenuViewport {
    PointerPage page;
    MenuRect normalized, clip;
    int width, height, zoom;
    /** Converts a window point to output pixels. */
    MenuPoint drawable(MenuPoint point, int window_width, int window_height) const;
    /** Converts a window point to menu units, or nothing when it falls outside the panel. */
    std::optional<MenuPoint> map(MenuPoint point, int window_width, int window_height) const;
    bool operator==(const MenuViewport &) const = default;
};

/** The placement of the menu rows inside a viewport, in output pixels. */
struct MenuLayout {
    MenuViewport view;
    int margin, left, top, line, visible, first;
    /** The row under a point, or minus one when none or past the count. */
    int row_at(MenuPoint point, int count) const;
    /** The left edge of the value column. */
    int value_left() const;
    /** The right edge of the value column. */
    int value_right() const;
    /** The navigation a click at a point means: confirm, or step left or right on a value row. */
    OptionsKey click_at(MenuPoint point, bool value_row) const;
};
/** The reference output the menu zoom is measured against, in output pixels. */
constexpr int menu_reference_width = 340, menu_reference_height = 220;
/** The APPLY CHANGES? dialog size in zoom units, sized to the title, YES and NO rows and prompts.
 */
constexpr int apply_dialog_width = 192, apply_dialog_height = 70;
/** Lays out the menu for a page in an output of the given size. */
MenuLayout menu_layout(Page page, bool full_screen, size_t selected, int width, int height);

/** The pointer buttons that act on the menu. */
enum class PointerButton { Left, Right };
/** Turns pointer motion, buttons and the wheel into menu focus and steps. */
class MenuPointer {
  public:
    /** Retargets the pointer to a layout and selection. A change cancels gestures in flight. */
    void target(const MenuLayout &layout, Page screen, size_t selection, bool blocked);
    /** Drops every gesture in flight. */
    void cancel();
    /** Hides the pointer and drops its gestures. */
    void hide();
    /** Shows the pointer and focuses the row under it. */
    void motion(PointerMenu &menu, std::optional<MenuPoint> point, const MenuLayout &layout);
    /** Starts a click on press and completes it on release over the same row. */
    void button(PointerMenu &menu, PointerButton button, bool down, std::optional<MenuPoint> point,
                const MenuLayout &layout);
    /** Steps a value row under the pointer or the selection with the wheel. */
    void wheel(PointerMenu &menu, int x, int y, std::optional<MenuPoint> point,
               const MenuLayout &layout);
    /** True while the pointer is shown. */
    bool visible() const {
        return visible_;
    }
    /** A counter that moves whenever the gestures in flight were dropped. */
    uint64_t epoch() const {
        return epoch_;
    }

  private:
    /** A press the pointer is tracking until its release. */
    struct Gesture {
        uint64_t epoch;
        int row;
        OptionsKey key;
    };
    std::optional<MenuViewport> view_;
    Page screen_ = Page::Root;
    size_t selection_ = 0;
    bool blocked_ = true, visible_ = false;
    uint64_t epoch_ = 0;
    std::array<std::optional<Gesture>, 2> gestures_;
};
