// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "sys/sys_public.h"
#include "ui_options.h"
#include "ui_archive.h"
#include "ui_button_icons.h"
#include "ui_font.h"

struct MenuRenderer {
    int measure_text(int scale, std::string_view text);
    void text(int x, int y, int scale, std::string_view text, uint32_t color);
    void fps_hud(dfs::sys::Size viewport, uint32_t rate);
    void draw(OptionsMenu &menu, const MenuLayout &layout, InputFamily family, std::optional<MenuPoint> cursor);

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
}
#endif
