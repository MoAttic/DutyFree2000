// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

struct UiTexture {
    uint32_t width, height, levels;
    // Palette entries and direct pixels use the disc's RGBA channel order and GS alpha.
    // Indexed levels contain one byte per pixel and follow one another, largest first.
    std::vector<std::array<uint8_t, 4>> palette;
    std::vector<uint8_t> pixels;
};

struct UiGlyph {
    uint16_t x1, y1, x2, y2;
    int y_offset;
};

struct UiFont {
    int32_t height, line_height;
    std::vector<UiGlyph> glyphs;
    std::vector<int16_t> extra, grid;
};

// Empty slots preserve the original table indices.
using UiStrings = std::vector<std::string>;

struct UiWidget {
    // Text may be a language index or a guest address. Addresses are identifiers.
    uint32_t text;
    uint16_t flags, id, item_flags;
    uint32_t data_ref;
    std::array<uint16_t, 4> direction;
};

struct UiLayout {
    // Static page or menu header and inline widgets. Addresses are identifiers.
    std::array<uint32_t, 4> header;
    std::vector<UiWidget> items;
};

struct UiAsset {
    std::string name;
    std::variant<UiTexture, UiFont, UiStrings, UiLayout> data;
};

// The extractor's TSUI stream is little endian. Ownership passes to the result.
// Invalid archives return an empty optional and publish no partial result.
std::optional<std::vector<UiAsset>> parse_ui_archive(std::span<const uint8_t> bytes);
