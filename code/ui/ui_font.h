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

/** One glyph of the font atlas: its pixel rectangle and its vertical offset from the baseline. */
struct GameGlyph {
    uint16_t x{}, y{}, w{}, h{};
    int8_t yoff{};
};

/** The canonical TimeSplitters font, loaded at runtime from the user's disc image and ELF. */
struct GameFont {
    /** The printable glyphs the font holds, from the space character up. */
    static constexpr size_t kGlyphCount = 96;
    /** Side of the kerning grid in classes. */
    static constexpr size_t kKerningClasses = 11;
    int width = 0;
    int height = 0;
    /** How many kerning words the extra table keeps for each glyph. */
    static constexpr size_t kWordsPerGlyph = 3;
    /** The line height of a font that has not loaded, in pixels. */
    static constexpr int kDefaultLineHeight = 12;
    int line_height = kDefaultLineHeight;
    std::array<GameGlyph, kGlyphCount> glyphs{};
    std::array<int32_t, kGlyphCount * kWordsPerGlyph> extra{};
    std::array<int32_t, kKerningClasses * kKerningClasses> grid{};
    bool has_kerning = false;
    std::vector<uint32_t> pixels; // 0xAABBGGRR atlas pixels

    /** True when the atlas has a size and exactly that many pixels. */
    bool valid() const {
        return width > 0 && height > 0 && pixels.size() == size_t(width) * size_t(height);
    }

    /** The extra advance in pixels between a character and the one that follows it. */
    int kerning(char first, char next) const;
    /** The width in atlas pixels of a string with kerning applied. */
    int measure_width(std::string_view text) const;
};

/** Reads size bytes at an offset of the pack file into dst. False on a short read. */
using PakReader = std::function<bool(uint64_t offset, void *dst, size_t size)>;

/** Decodes a Q8, M8 or Q6 image into 0xAABBGGRR pixels. False when the bytes are not one. */
bool decode_qpm_rgba(std::span<const uint8_t> raw, int &width, int &height,
                     std::vector<uint32_t> &rgba);
/** Extracts an uncompressed entry of a P4CK pack by name. False when it is absent or unsafe. */
bool extract_p4ck_entry(const PakReader &read, uint64_t pak_size, std::string_view name,
                        std::vector<uint8_t> &out);
/** The guest RAM and the address inside it of the font record table. */
struct GuestFontTables {
    const uint8_t *ram;
    size_t ram_size;
    uint32_t fonts_addr;
};
/** Builds the font from the guest's RAM tables and the decoded atlas. False when they are bad. */
bool load_game_font_from_ram(const GuestFontTables &tables, int font_index,
                             std::span<const uint8_t> qpm_raw, GameFont &out);

/** Installs the font the menu draws with. An invalid font removes it. */
void set_game_font(GameFont font);
/** The installed font, or null when there is none. */
const GameFont *game_font();
/**
 * Counts the installs and removals, so a cache of the font atlas knows when it is stale. Grows by
 * one at every set_game_font and clear_game_font.
 */
uint64_t game_font_generation();
/** Removes the installed font. */
void clear_game_font();

} // namespace dfs::ui
