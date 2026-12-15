// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ui_options.h"
#include "ui_archive.h"
#include "ui_button_icons.h"

#ifdef TS_WITH_SDL
struct MenuRenderer {
    void text(int x, int y, int scale, std::string_view text, uint32_t color);
    void draw(OptionsMenu &menu, const MenuLayout &layout, InputFamily family, std::optional<MenuPoint> cursor);

private:
    void prompts(InputFamily family, int x, int y, int scale, uint32_t color);
};

namespace dfs::ui {
void attach(OptionsMenu &menu, OptionsSettings &store);
void pump(OptionsContext context);
void wait(OptionsContext context);
void suppress();
InputFamily family();
std::optional<MenuPoint> cursor(const MenuLayout &layout);
}
#endif
