// SPDX-License-Identifier: GPL-3.0-or-later
#include "r_public.h"
#include "ui/ui_public.h"

namespace dfs::renderer {
Overlay overlay(bool menu, bool fps) {
    if (menu) return Overlay::Menu;
    return fps ? Overlay::Fps : Overlay::None;
}

#ifdef TS_WITH_SDL
void composite(OptionsMenu *menu, bool fps, sys::Size size) {
    static uint64_t last;
    switch (overlay(menu && menu->open(), fps)) {
    case Overlay::Menu: {
        const auto layout = menu_layout(menu->page(), menu->style().full_screen, menu->selected(), size.w, size.h);
        MenuRenderer{}.draw(*menu, layout, ui::family(), ui::cursor(layout));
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
#endif
}
