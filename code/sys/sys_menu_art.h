// SPDX-License-Identifier: GPL-3.0-or-later
/** The letters, arrows, frame and cursors of the menus, made at run time from the disc of the
 * player and from the mod in use. Places are in menu units: a canvas of 640 by 480, whose 224 field
 * lines fill the height, so a unit is as wide as it is high. */
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <vector>

namespace dfs::sys {
/** The height of one field line, in units. */
inline constexpr float kMenuLine = 480.0f / 224.0f;
/** The fonts of the menus, in the order of the font table of the game: font09 for the tabs, font07
 *  for hints and help, and newsfont for the rows. */
enum class MenuFace { Tab, Small, Large };
inline constexpr size_t kMenuFaces = 3;
/** The characters a font holds, from the space to the tilde. */
inline constexpr int kFirstLetter = 32;
inline constexpr size_t kLetters = 95;
/** The classes a letter can belong to on either side of a pair. */
inline constexpr size_t kKernSide = 11;

/** A rectangle, in texels of a picture or in units. */
struct MenuRect {
    float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
};

/** A shape of the distance field: where it lies in the field, and where it is drawn from the top
 *  left of its line. A shape without a width draws nothing. */
struct MenuShape {
    MenuRect source;
    MenuRect place;
};

/** One letter with its spacing, in units. */
struct MenuLetter {
    MenuShape shape;
    int width = 0;
    int bearing = 0;   /**< What its advance adds to its width. */
    size_t row = 0;    /**< Its class as the left letter of a pair. */
    size_t column = 0; /**< Its class as the right letter of a pair. */
};

/** One font of the disc. */
struct MenuFont {
    std::array<MenuLetter, kLetters> letters;
    std::array<int, kKernSide * kKernSide> kerning{};
};

/** A picture, 0xAABBGGRR texels with full alpha at 255, row 0 on top. */
struct MenuImage {
    int width = 0, height = 0;
    std::vector<uint32_t> texels;
};

/** Everything the menus draw that comes from the disc. */
struct MenuArt {
    std::array<MenuFont, kMenuFaces> fonts;
    MenuShape left_arrow, right_arrow;
    /** The distance field of every shape, whose alpha is 128 on an edge. */
    MenuImage field;
    /** How many texels lie between an edge and the end of the field. */
    float spread = 0.0f;
    /** The frame of a question, three by three parts of one size. */
    MenuImage frame;
};

/** The sides of the cursor pictures in one cursor sheet, the largest first. The left column holds
 *  the cursor and the right one the cursor over something to press. */
inline constexpr std::array<int, 3> kCursorSides = {128, 64, 32};
/** The part of its side that the tip of a cursor stands in from the top and from the left. */
inline constexpr float kCursorTip = 1.0f / 16.0f;

/** Where the art comes from. */
struct MenuArtSource {
    /** Makes the art. Throws and says what is missing when it cannot. */
    std::function<MenuArt()> art;
    /** Makes the sheet of a cursor style, counted from zero, or nothing when it has no pictures. */
    std::function<std::optional<MenuImage>(int style)> cursor;
};
/** Sets where the art comes from and forgets what was made before. */
void use_menu_art(MenuArtSource source);
/** The art, made on the first call. Throws without a source. */
const MenuArt &menu_art();
/** The sheet of a cursor style, made on the first call, or null when the style has no pictures.
 *  Throws without a source. */
const MenuImage *menu_cursor(int style);

/** A letter of a text and how far right of the start of the text it stands, in units. */
struct PlacedLetter {
    const MenuLetter *letter;
    float x;
};
/** Places the letters of a UTF-8 text as the game does. An accented Latin letter shows as its base
 *  letter, and any other character the font lacks as a question mark. */
std::vector<PlacedLetter> menu_letters(MenuFace face, std::string_view text);
/** The width of a text in units, as the game measures it. */
float menu_text_width(MenuFace face, std::string_view text);
} // namespace dfs::sys
