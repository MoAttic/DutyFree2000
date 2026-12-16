// SPDX-License-Identifier: GPL-3.0-or-later
#include "r_public.h"
#include "ui/ui_public.h"

namespace dfs::renderer {
Overlay overlay(bool menu, bool fps) {
    if (menu) return Overlay::Menu;
    return fps ? Overlay::Fps : Overlay::None;
}

OptionsKey menu_key_from_native(uint16_t pressed, int prev_lx, int prev_ly, int lx, int ly) {
    if ((pressed & (1u << 4)) || (ly < 64 && prev_ly >= 64)) return OptionsKey::Up;
    if ((pressed & (1u << 6)) || (ly > 192 && prev_ly <= 192)) return OptionsKey::Down;
    if ((pressed & (1u << 7)) || (lx < 64 && prev_lx >= 64)) return OptionsKey::Left;
    if ((pressed & (1u << 5)) || (lx > 192 && prev_lx <= 192)) return OptionsKey::Right;
    if (pressed & ((1u << 14) | (1u << 3))) return OptionsKey::Confirm;
    if (pressed & ((1u << 13) | (1u << 0))) return OptionsKey::Back;
    return OptionsKey::None;
}

void composite(OptionsMenu *menu, bool fps, sys::Size size, InputFamily family, std::optional<MenuPoint> cursor) {
    static uint64_t last;
    switch (overlay(menu && menu->open(), fps)) {
    case Overlay::Menu: {
        const auto layout = menu_layout(menu->page(), menu->style().full_screen, menu->selected(), size.w, size.h);
        MenuRenderer{}.draw(*menu, layout, family, cursor);
        break;
    }
    case Overlay::Fps: {
        auto now = sys::monotonic_ns();
        if (last && now > last) {
            auto rate = 1000000000ULL / (now - last);
            MenuRenderer{}.text(12, 12, 2, std::to_string(rate) + " FPS", 0xffffffff);
        }
        last = now;
        break;
    }
    case Overlay::None: break;
    }
}
}
