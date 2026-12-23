// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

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
enum class OptionsKey { None, Up, Down, Left, Right, Confirm, Back };

struct OptionsRow {
    std::string label, value;
    bool enabled = true, adjustable = false;
};
struct PointerMenu {
    virtual std::vector<OptionsRow> rows() = 0;
    virtual void focus(size_t row) = 0;
    virtual void step(OptionsKey key) = 0;
    virtual ~PointerMenu() = default;
};

struct MenuPoint {
    double x, y;
};
struct MenuRect {
    double x, y, width, height;
    bool contains(MenuPoint point) const;
    bool operator==(const MenuRect &) const = default;
};

enum class PointerPage { Game, Options, Controls };
PointerPage pointer_page(Page page);

struct MenuViewport {
    PointerPage page;
    MenuRect normalized, clip;
    int width, height, zoom;
    MenuPoint drawable(MenuPoint point, int window_width, int window_height) const;
    std::optional<MenuPoint> map(MenuPoint point, int window_width, int window_height) const;
    bool operator==(const MenuViewport &) const = default;
};

struct MenuLayout {
    MenuViewport view;
    int margin, left, top, line, visible, first;
    int row_at(MenuPoint point, int count) const;
    int value_left() const;
    int value_right() const;
    OptionsKey click_at(MenuPoint point, bool value_row) const;
};
// APPLY CHANGES? dialog size in zoom units, sized to the title, the YES and NO rows and the
// prompts.
constexpr int apply_dialog_width = 192, apply_dialog_height = 70;
MenuLayout menu_layout(Page page, bool full_screen, size_t selected, int width, int height);

enum class PointerButton { Left, Right };
class MenuPointer {
  public:
    void target(const MenuLayout &layout, Page screen, size_t selection, bool blocked);
    void cancel();
    void hide();
    void motion(PointerMenu &menu, std::optional<MenuPoint> point, const MenuLayout &layout);
    void button(PointerMenu &menu, PointerButton button, bool down, std::optional<MenuPoint> point,
                const MenuLayout &layout);
    void wheel(PointerMenu &menu, int x, int y, std::optional<MenuPoint> point,
               const MenuLayout &layout);
    bool visible() const {
        return visible_;
    }
    uint64_t epoch() const {
        return epoch_;
    }

  private:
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
