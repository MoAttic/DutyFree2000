// SPDX-License-Identifier: GPL-3.0-or-later
// The models that the mouse cursors of the menus show. The setup reads them out of the object files
// of the disc and writes them as open OBJ files, and the game reads those.
#pragma once
#include "cursor_files.h"
#include "png.h"
#include "sys/sys_menu_art.h"
#include "texture_reader.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace df::level {

/** The numbers of a place or of a color, and the corners of a triangle. */
inline constexpr size_t kModelAxes = 3, kTriangleCorners = 3;

/** One corner of a model, in the units and the axes of the disc, where y points up. */
struct ModelCorner {
    std::array<float, kModelAxes> place{};
    /** Where it reads its texture, in widths and heights, v up. */
    std::array<float, 2> uv{};
    /** The color of the disc, where 1 leaves a texel as it is. */
    std::array<float, kModelAxes> tint{};
};
/** One triangle of a model. */
struct ModelTriangle {
    std::array<ModelCorner, kTriangleCorners> corners;
    uint32_t part = 0; /**< The part of the object file it belongs to, counted from zero. */
};
/** A model with the textures its cursor is painted with. */
struct CursorModel {
    std::vector<ModelTriangle> triangles;
    std::vector<dfs::sys::MenuImage> textures;
};

/** Says whether a triangle covers anything. The strips of the disc turn on some that do not. */
bool has_area(const ModelTriangle &t);
/** Every triangle with an area of an object file of the disc. Throws std::runtime_error for a
 *  record that lies outside the file. */
std::vector<ModelTriangle> read_model(std::span<const uint8_t> file);
/** The connected piece of a model part with the second most triangles, which is the one shard that
 *  stands apart from the crystals. Throws when the part has fewer than two pieces. */
std::vector<ModelTriangle> second_piece(const std::vector<ModelTriangle> &model, uint32_t part);

/** A model as an OBJ file, with the color of a corner behind its place. */
std::string write_obj(const std::vector<ModelTriangle> &model);
/** The triangles of an OBJ file. A face with more corners is cut into triangles, and a corner
 *  without a color is white. Throws std::runtime_error for a line that does not hold. */
std::vector<ModelTriangle> read_obj(std::string_view text);

/** Texels as the pixels of a PNG picture. */
png::Picture png_picture(const dfs::sys::MenuImage &image);
/** The pixels of a PNG picture as texels. */
dfs::sys::MenuImage menu_image(const png::Picture &picture);

/** Reads the open files of a cursor. */
CursorModel load_cursor(const TextureReader &read, const CursorFiles &files);

} // namespace df::level
