// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

/** How many channels one palette entry or direct pixel has: red, green, blue and alpha. */
inline constexpr size_t kTextureChannels = 4;
/** How many neighbor links one widget has: up, down, left and right. */
inline constexpr size_t kWidgetLinks = 4;
/** How many header words a layout page leads with. */
inline constexpr size_t kLayoutHeaderWords = 4;

/** One UI texture with its mip levels, either direct RGBA or indexed through a palette. */
struct UiTexture {
    uint32_t width, height, levels;
    // Palette entries and direct pixels use the disc's RGBA channel order and GS alpha.
    // Indexed levels contain one byte per pixel and follow one another, largest first.
    std::vector<std::array<uint8_t, kTextureChannels>> palette;
    std::vector<uint8_t> pixels;
};

/** One glyph rectangle of a UI font with its vertical offset. */
struct UiGlyph {
    uint16_t x1, y1, x2, y2;
    int y_offset;
};

/** A UI font: its heights, its glyph rectangles and its two kerning tables. */
struct UiFont {
    int32_t height, line_height;
    std::vector<UiGlyph> glyphs;
    std::vector<int16_t> extra, grid;
};

/** The string table of a UI. Empty slots preserve the original table indices. */
using UiStrings = std::vector<std::string>;

/** One widget of a UI layout, with its text, its flags and its four neighbor links. */
struct UiWidget {
    // Text may be a language index or a guest address. Addresses are identifiers.
    uint32_t text;
    uint16_t flags, id, item_flags;
    uint32_t data_ref;
    std::array<uint16_t, kWidgetLinks> direction;
};

/** A UI page: its header words and its widgets. */
struct UiLayout {
    // Static page or menu header and inline widgets. Addresses are identifiers.
    std::array<uint32_t, kLayoutHeaderWords> header;
    std::vector<UiWidget> items;
};

/** One named asset of a UI archive, holding a texture, a font, a string table or a layout. */
struct UiAsset {
    std::string name;
    std::variant<UiTexture, UiFont, UiStrings, UiLayout> data;
};

/**
 * Parses the extractor's TSUI stream, which is little endian. Ownership passes to the result.
 * Invalid archives return an empty optional and publish no partial result.
 */
std::optional<std::vector<UiAsset>> parse_ui_archive(std::span<const uint8_t> bytes);
