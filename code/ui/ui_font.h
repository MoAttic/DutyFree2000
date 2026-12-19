// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string_view>
#include <vector>

namespace dfs::ui {

struct GameGlyph {
    uint16_t x{}, y{}, w{}, h{};
    int8_t yoff{};
};

// Canonical TimeSplitters font loaded at runtime from the user's disc image and ELF.
struct GameFont {
    int width = 0;
    int height = 0;
    int line_height = 12;
    std::array<GameGlyph, 96> glyphs{};
    std::array<int32_t, 96 * 3> extra{};
    std::array<int32_t, 121> grid{};
    bool has_kerning = false;
    std::vector<uint32_t> pixels; // 0xAABBGGRR atlas pixels

    bool valid() const {
        return width > 0 && height > 0 && pixels.size() == size_t(width) * size_t(height);
    }

    int kerning(char first, char next) const;
    int measure_width(std::string_view text) const;
};

using PakReader = std::function<bool(uint64_t offset, void *dst, size_t size)>;

bool decode_qpm_rgba(std::span<const uint8_t> raw, int &width, int &height,
                     std::vector<uint32_t> &rgba);
bool extract_p4ck_entry(const PakReader &read, uint64_t pak_size, std::string_view name,
                        std::vector<uint8_t> &out);
bool load_game_font_from_ram(const uint8_t *ram, size_t ram_size, uint32_t fonts_addr,
                             int font_index, std::span<const uint8_t> qpm_raw, GameFont &out);

void set_game_font(GameFont font);
const GameFont *game_font();
// Grows by one at every set_game_font and clear_game_font, so a cache of the font atlas knows when
// it is stale.
uint64_t game_font_generation();
void clear_game_font();

} // namespace dfs::ui
