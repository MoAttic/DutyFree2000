// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui_public.h"
#include "sys/sys_public.h"
#include <algorithm>

namespace sys = dfs::sys;
using sys::fill;

// Original host glyphs. Five rows of five pixels, packed high row first.
void MenuRenderer::text(int x, int y, int scale, std::string_view text, uint32_t color) {
    for (unsigned char c : text) {
        const auto glyph = prompt_glyph(c);
        for (int row = 0; row < 5; ++row)
            for (int col = 0; col < 5; ++col)
                if (glyph & (1u << (24 - row * 5 - col)))
                    fill({x + col * scale, y + row * scale, scale, scale}, color);
        x += 6 * scale;
    }
}

void MenuRenderer::prompts(InputFamily family, int x, int y, int scale, uint32_t color) {
    constexpr int columns = int(MenuPrompt::Back) + 1;
    constexpr int rows = int(InputFamily::PS2) + 1;
    constexpr int cell_width = PromptImage::max_width, cell_height = PromptImage::height;
    constexpr int width = columns * cell_width, height = rows * cell_height;
    if (!sys::atlas_ready()) {
        std::array<Rgba8, width * height> pixels{};
        for (int row = 0; row < rows; ++row)
            for (int col = 0; col < columns; ++col)
                blit_prompt(button_icon(InputFamily(row), MenuPrompt(col)), pixels, width, height,
                            col * cell_width, row * cell_height);
        if (!sys::upload_atlas(pixels.data(), {width, height})) {
            text(x, y, scale, "MOVE  CONFIRM  BACK", color);
            return;
        }
    }
    const bool positional = family == InputFamily::SWITCH &&
        !sys::button_labels();
    for (int col = 0; col < columns; ++col) {
        const int icon = positional && col > 0 ? columns - col : col;
        const int icon_width = button_icon(family, MenuPrompt(icon)).width;
        const sys::Rect source{icon * cell_width, int(family) * cell_height, icon_width, cell_height};
        const sys::Rect dest{x, y, icon_width * scale, cell_height * scale};
        sys::draw_icon(source, dest);
        x += (icon_width + 4) * scale;
    }
}

void MenuRenderer::draw(OptionsMenu &menu, const MenuLayout &layout, InputFamily family,
                        std::optional<MenuPoint> cursor) {
    const auto style = menu.style();
    const auto rows = menu.rows();
    const auto &[view, margin, left, top, line, visible, first] = layout;
    const int scale = view.zoom, panel_width = int(view.clip.width);
    const sys::Rect clip{margin, margin, panel_width, int(view.clip.height)};
    sys::clip(&clip);
    fill(clip, style.panel);
    text(left, margin + 10 * scale, scale * 2, menu.title(), style.accent);
    const int count = std::min(visible, int(rows.size()) - first);
    for (int offset = 0; offset < count; ++offset) {
        int index = first + offset;
        int y = top + offset * line;
        bool selected = size_t(index) == menu.selected();
        if (selected) fill({left - 4 * scale, y - 2 * scale, panel_width - 16 * scale, line}, style.accent);
        const uint32_t ink = !rows[index].enabled ? 0x9b9b9bff : selected ? 0x10141aff : 0xffffffff;
        const auto &row = rows[index];
        text(left, y, scale, row.label, ink);
        const bool arrows = row.enabled && row.adjustable && layout.value_right() - layout.value_left() >= 24 * scale;
        if (arrows) {
            text(layout.value_left(), y, scale, "<", ink);
            text(layout.value_right(), y, scale, ">", ink);
        }
        const int end = arrows ? layout.value_right() - 3 * scale : view.width - margin - 12 * scale;
        const auto value = row.value.substr(0, std::max(0, (end - layout.value_left() - 7 * scale) / (6 * scale)));
        text(end - int(value.size()) * 6 * scale, y, scale, value, ink);
    }
    const int footer_y = view.height - margin - 15 * scale;
    if (menu.error().empty()) {
        prompts(family, left, footer_y, scale, style.accent);
    } else {
        text(left, footer_y, scale, menu.error(), style.accent);
    }
    if (cursor) {
        const int x = int(cursor->x), y = int(cursor->y);
        for (int row = 0; row < 8; ++row) {
            fill({x, y + row * scale, (1 + row / 2) * scale, scale}, 0x10141aff);
            if (row >= 2 && row <= 6)
                fill({x + scale, y + row * scale, std::max(1, row / 2 - 1) * scale, scale}, style.accent);
        }
    }
    sys::clip(nullptr);
}
