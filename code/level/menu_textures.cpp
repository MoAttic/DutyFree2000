// SPDX-License-Identifier: GPL-3.0-or-later
#include "menu_textures.h"
#include "png.h"
#include "qpm.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace df::level {
namespace {
using dfs::sys::MenuArt;
using dfs::sys::MenuImage;
using dfs::sys::MenuRect;
using dfs::sys::MenuShape;

/** The textures of the fonts in the order of MenuFace, and of the arrows and the frame. */
constexpr std::array<const char *, dfs::sys::kMenuFaces> kFontTextures = {
    "textures/misc/font09.qpm", "textures/misc/font07.qpm", "textures/misc/newsfont.qpm"};
constexpr const char *kLeftArrow = "textures/misc/mm_cursor21.qpm";
constexpr const char *kRightArrow = "textures/misc/mm_cursor22.qpm";
constexpr const char *kFrame = "textures/misc/mm_edge.qpm";

/** The sizes of the records of the program. */
constexpr uint32_t kFontBytes = 24, kLetterBytes = 10, kSpacingBytes = 12;
/** The byte positions inside them. */
constexpr size_t kFontSpacing = 4, kFontKerning = 8;
constexpr size_t kLetterTop = 2, kLetterRight = 4, kLetterBottom = 6, kLetterDown = 8;
constexpr size_t kSpacingRow = 4, kSpacingBearing = 8;

/** The alpha of the disc that covers a texel whole. */
constexpr float kFullAlpha = 128.0f;
constexpr size_t kAlphaByte = 3;
constexpr uint32_t kGreenShift = 8, kBlueShift = 16, kAlphaShift = 24;
constexpr uint32_t kByte = 255, kWhite = 0x00ffffffu;

/** The texels of the field in one unit, and the samples a side of a texel is made from. */
constexpr int kTexelsPerUnit = 2, kSamplesPerTexel = 2;
constexpr int kSamplesPerUnit = kTexelsPerUnit * kSamplesPerTexel;
/** The texels from an edge to the end of the field, and the units left clear for it. */
constexpr int kSpread = 4;
constexpr float kClear = static_cast<float>(kSpread) / kTexelsPerUnit;
/** The samples from an edge to the end of the field. */
constexpr int kReach = kSpread * kSamplesPerTexel;
constexpr int kFieldWidth = 1024;
constexpr float kEdgeLevel = 127.5f;
constexpr float kInside = 0.5f;
/** The texels that a resampled one is made from. */
constexpr size_t kCurveTexels = 4;

/** Reads a little endian number out of a record. */
template <class T> T number(std::span<const uint8_t> bytes, size_t at) {
    T value;
    std::memcpy(&value, bytes.subspan(at, sizeof value).data(), sizeof value);
    return value;
}

/** A grid of numbers. */
struct Plane {
    int width = 0, height = 0;
    std::vector<float> values;
    /** Makes a grid of zeros. */
    Plane(int across, int down)
        : width(across), height(down),
          values(static_cast<size_t>(across) * static_cast<size_t>(down)) {}
    /** The number at a place inside the grid. */
    float &at(int x, int y) {
        return values[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)];
    }
    /** The number at a place, zero outside the grid. */
    float or_zero(int x, int y) const {
        const bool across = x >= 0 && x < width, down = y >= 0 && y < height;
        return !across || !down ? 0.0f
                                : values[static_cast<size_t>(y) * static_cast<size_t>(width) +
                                         static_cast<size_t>(x)];
    }
};

/** The largest level of a texture as RGBA texels with full alpha at 255. */
MenuImage decode(const TextureReader &read, const char *name) {
    const std::vector<uint8_t> file = read(name);
    const qpm::Texture source = qpm::parse(file);
    MenuImage out{static_cast<int>(source.width), static_cast<int>(source.height), {}};
    out.texels.resize(size_t{source.width} * source.height);
    for (size_t at = 0; at < out.texels.size(); ++at) {
        const uint8_t *color = source.colors
                                   ? &source.palette[size_t{source.pixels[at]} * qpm::kColorBytes]
                                   : &source.pixels[at * qpm::kColorBytes];
        const float alpha = static_cast<float>(color[kAlphaByte]) / kFullAlpha;
        const auto level = static_cast<uint32_t>(std::lround(std::min(alpha, 1.0f) * float(kByte)));
        out.texels[at] = uint32_t{color[0]} | uint32_t{color[1]} << kGreenShift |
                         uint32_t{color[2]} << kBlueShift | level << kAlphaShift;
    }
    return out;
}

/** The alpha of a part of a picture, 0 to 1. Throws when the part leaves the picture. */
Plane alpha_of(const MenuImage &image, const LetterRecord &part) {
    const auto fits = [](int start, int length, int whole) {
        return start >= 0 && length >= 0 && start + length <= whole;
    };
    if (!fits(part.x, part.width, image.width) || !fits(part.y, part.height, image.height)) {
        throw std::runtime_error("A letter lies outside the texture of its font");
    }
    Plane out(part.width, part.height);
    for (int y = 0; y < part.height; ++y) {
        for (int x = 0; x < part.width; ++x) {
            const auto at = static_cast<size_t>(part.y + y) * static_cast<size_t>(image.width) +
                            static_cast<size_t>(part.x + x);
            out.at(x, y) =
                static_cast<float>(image.texels[at] >> kAlphaShift) / static_cast<float>(kByte);
        }
    }
    return out;
}

/** The weights of the four texels around a place on the smooth curve of Catmull and Rom through
 * them. They add up to 1, and their middle lies on the place. */
std::array<float, kCurveTexels> curve(float part) {
    const float square = part * part, cube = square * part;
    const float before = 0.5f * (2.0f * square - part - cube), after = 0.5f * (cube - square);
    const float next = part + before - 2.0f * after;
    return {before, 1.0f - before - next - after, next, after};
}

/** Resamples each row of a grid and turns rows into columns, so two calls resample both sides. A
 *  texel is pitch units long and clear units are added at both ends. */
Plane resample_turned(const Plane &in, float pitch, int count) {
    Plane out(in.height, count);
    for (int at = 0; at < count; ++at) {
        const float unit = (static_cast<float>(at) + 0.5f) / kSamplesPerUnit - kClear;
        const float place = unit / pitch - 0.5f;
        const float first = std::floor(place);
        const auto weights = curve(place - first);
        for (int line = 0; line < in.height; ++line) {
            float sum = 0.0f;
            int texel = static_cast<int>(first) - 1;
            for (const float weight : weights) {
                sum += weight * in.or_zero(texel++, line);
            }
            out.at(line, at) = sum;
        }
    }
    return out;
}

/** The samples down to the nearest one that is inside or outside, at most just past the reach. */
Plane distance_down(const Plane &shape, bool inside) {
    Plane out(shape.width, shape.height);
    for (int x = 0; x < shape.width; ++x) {
        const auto sweep = [&](int from, int to, int step) {
            float distance = kReach + 1;
            for (int y = from; y != to; y += step) {
                const bool found = (shape.or_zero(x, y) >= kInside) == inside;
                distance = found ? 0.0f : std::min(distance + 1.0f, float(kReach + 1));
                out.at(x, y) = std::min(out.at(x, y), distance);
            }
        };
        for (int y = 0; y < shape.height; ++y) {
            out.at(x, y) = kReach + 1;
        }
        sweep(0, shape.height, 1);
        sweep(shape.height - 1, -1, -1);
    }
    return out;
}

/** The distance of every sample from the edge of the shape, in samples, above zero inside. */
Plane signed_distance(const Plane &shape) {
    const Plane to_inside = distance_down(shape, true), to_outside = distance_down(shape, false);
    Plane out(shape.width, shape.height);
    for (int y = 0; y < shape.height; ++y) {
        for (int x = 0; x < shape.width; ++x) {
            const bool inside = shape.or_zero(x, y) >= kInside;
            const Plane &down = inside ? to_outside : to_inside;
            // One sample past the reach, so a place deep inside or far outside ends the field.
            float square = float(kReach + 1) * float(kReach + 1);
            const int last = std::min(x + kReach, shape.width - 1);
            for (int near = std::max(x - kReach, 0); near <= last; ++near) {
                const auto across = static_cast<float>(near - x);
                const float lines = down.or_zero(near, y);
                square = std::min(square, across * across + lines * lines);
            }
            // The edge runs halfway between the two nearest samples.
            const float distance = std::sqrt(square) - kInside;
            out.at(x, y) = inside ? distance : -distance;
        }
    }
    return out;
}

/** Fills the distance field with shapes, row after row. */
class Field {
  public:
    /** Adds a shape whose texels are pitch units long on each side, drawn from a place of the text
     *  line, and says where it went. */
    MenuShape add(const Plane &alpha, MenuRect pitch, float down) {
        const float width = float(alpha.width) * pitch.w + 2 * kClear;
        const float height = float(alpha.height) * pitch.h + 2 * kClear;
        const int across = static_cast<int>(std::ceil(width * kTexelsPerUnit));
        const int lines = static_cast<int>(std::ceil(height * kTexelsPerUnit));
        const Plane turned = resample_turned(alpha, pitch.w, across * kSamplesPerTexel);
        Plane edge = signed_distance(resample_turned(turned, pitch.h, lines * kSamplesPerTexel));
        make_room(across, lines);
        for (int y = 0; y < lines; ++y) {
            for (int x = 0; x < across; ++x) {
                texel(x_ + x, y_ + y) = level(edge, x, y);
            }
        }
        const auto w = static_cast<float>(across), h = static_cast<float>(lines);
        const MenuShape out{{static_cast<float>(x_), static_cast<float>(y_), w, h},
                            {-kClear, down - kClear, w / kTexelsPerUnit, h / kTexelsPerUnit}};
        x_ += across;
        return out;
    }
    /** Gives the field away. */
    MenuImage take() {
        image_.height = y_ + shelf_;
        return std::move(image_);
    }

  private:
    /** Opens a new row when the shape does not fit this one, and makes the field high enough. */
    void make_room(int width, int height) {
        if (width > kFieldWidth) {
            throw std::runtime_error("A letter is wider than the letter field");
        }
        if (x_ + width > kFieldWidth) {
            x_ = 0;
            y_ += shelf_;
            shelf_ = 0;
        }
        shelf_ = std::max(shelf_, height);
        image_.texels.resize(static_cast<size_t>(kFieldWidth) * static_cast<size_t>(y_ + shelf_),
                             kWhite);
    }
    /** One texel of the field. */
    uint32_t &texel(int x, int y) {
        return image_.texels[static_cast<size_t>(y) * size_t{kFieldWidth} + static_cast<size_t>(x)];
    }
    /** The texel over the samples of its square. */
    static uint32_t level(Plane &edge, int x, int y) {
        float sum = 0.0f;
        for (int down = 0; down < kSamplesPerTexel; ++down) {
            for (int across = 0; across < kSamplesPerTexel; ++across) {
                sum += edge.at(x * kSamplesPerTexel + across, y * kSamplesPerTexel + down);
            }
        }
        const float samples = kSamplesPerTexel * kSamplesPerTexel;
        const float part = std::clamp(sum / samples / float(kReach), -1.0f, 1.0f);
        return kWhite | static_cast<uint32_t>(std::lround(kEdgeLevel + kEdgeLevel * part))
                            << kAlphaShift;
    }

    MenuImage image_{kFieldWidth, 0, {}};
    int x_ = 0, y_ = 0, shelf_ = 0;
};

/** A whole picture as one part. */
LetterRecord whole(const MenuImage &image) {
    LetterRecord out;
    out.width = image.width;
    out.height = image.height;
    return out;
}

/** The mean of a square of texels of a cursor picture, whose colors count by their alpha. */
uint32_t mean_texel(const png::Picture &picture, int left, int top, int side) {
    std::array<uint32_t, kAlphaByte + 1> sum{};
    for (int part = 0; part < side * side; ++part) {
        const int x = left + part % side, y = top + part / side;
        const auto at = static_cast<size_t>(y) * picture.width + static_cast<size_t>(x);
        const uint8_t *from = &picture.rgba[at * sum.size()];
        for (size_t i = 0; i < kAlphaByte; ++i) {
            sum[i] += uint32_t{from[i]} * from[kAlphaByte];
        }
        sum[kAlphaByte] += from[kAlphaByte];
    }
    const uint32_t alpha = std::max(sum[kAlphaByte], 1u);
    const uint32_t level = sum[kAlphaByte] / static_cast<uint32_t>(side * side);
    return sum[0] / alpha | sum[1] / alpha << kGreenShift | sum[2] / alpha << kBlueShift |
           level << kAlphaShift;
}

/** Copies a picture into a column of the sheet, once in every size. */
void add_cursor(MenuImage &sheet, std::span<const uint8_t> file, int column) {
    const png::Picture picture = png::decode(file);
    constexpr int side = dfs::sys::kCursorSides.front();
    if (picture.width != uint32_t{side} || picture.height != uint32_t{side}) {
        throw std::runtime_error("A cursor picture is not 128 pixels square");
    }
    int top = 0;
    for (const int size : dfs::sys::kCursorSides) {
        const int step = side / size;
        for (int at = 0; at < size * size; ++at) {
            const int x = at % size, y = at / size;
            const auto row = static_cast<size_t>(top + y) * static_cast<size_t>(sheet.width);
            sheet.texels[row + static_cast<size_t>(column + x)] =
                mean_texel(picture, x * step, y * step, step);
        }
        top += size;
    }
}
} // namespace

LetterTables read_letter_tables(const ProgramReader &program, uint32_t fonts) {
    LetterTables out;
    constexpr auto letters = static_cast<uint32_t>(dfs::sys::kLetters);
    for (size_t face = 0; face < out.size(); ++face) {
        const auto font = program(fonts + static_cast<uint32_t>(face) * kFontBytes, kFontBytes);
        const auto glyphs = program(number<uint32_t>(font, 0), letters * kLetterBytes);
        const auto spacing = program(number<uint32_t>(font, kFontSpacing), letters * kSpacingBytes);
        const auto pairs =
            program(number<uint32_t>(font, kFontKerning), uint32_t{sizeof out[face].kerning});
        std::memcpy(out[face].kerning.data(), pairs.data(), sizeof out[face].kerning);
        for (size_t at = 0; at < letters; ++at) {
            const auto glyph = glyphs.subspan(at * kLetterBytes, kLetterBytes);
            const auto space = spacing.subspan(at * kSpacingBytes, kSpacingBytes);
            LetterRecord &letter = out[face].letters[at];
            letter.x = number<uint16_t>(glyph, 0);
            letter.y = number<uint16_t>(glyph, kLetterTop);
            // The program names the last texel of each side.
            letter.width = number<uint16_t>(glyph, kLetterRight) + 1 - letter.x;
            letter.height = number<uint16_t>(glyph, kLetterBottom) + 1 - letter.y;
            letter.down = static_cast<int>(number<int8_t>(glyph, kLetterDown));
            letter.column = number<uint32_t>(space, 0);
            letter.row = number<uint32_t>(space, kSpacingRow);
            letter.bearing = number<int32_t>(space, kSpacingBearing);
        }
    }
    return out;
}

MenuArt read_menu_art(const TextureReader &read, const LetterTables &tables) {
    MenuArt out;
    Field field;
    for (size_t face = 0; face < tables.size(); ++face) {
        const MenuImage texture = decode(read, kFontTextures[face]);
        out.fonts[face].kerning = tables[face].kerning;
        for (size_t at = 0; at < dfs::sys::kLetters; ++at) {
            const LetterRecord &from = tables[face].letters[at];
            dfs::sys::MenuLetter &letter = out.fonts[face].letters[at];
            letter = {{}, from.width, from.bearing, from.row, from.column};
            // The first one is the space, which draws nothing.
            if (at > 0) {
                // One texel of a font is one unit across and one field line down.
                letter.shape = field.add(alpha_of(texture, from), {0, 0, 1.0f, dfs::sys::kMenuLine},
                                         float(from.down) * dfs::sys::kMenuLine);
            }
        }
    }
    for (const auto &[name, shape] :
         {std::pair{kLeftArrow, &out.left_arrow}, std::pair{kRightArrow, &out.right_arrow}}) {
        // The game draws a picture at half as many lines as it has rows.
        const MenuImage arrow = decode(read, name);
        *shape =
            field.add(alpha_of(arrow, whole(arrow)), {0, 0, 1.0f, dfs::sys::kMenuLine / 2}, 0.0f);
    }
    out.field = field.take();
    out.spread = kSpread;
    out.frame = decode(read, kFrame);
    return out;
}

MenuImage cursor_sheet(std::span<const uint8_t> normal, std::span<const uint8_t> hover) {
    constexpr int side = dfs::sys::kCursorSides.front();
    MenuImage sheet{2 * side, 0, {}};
    for (const int size : dfs::sys::kCursorSides) {
        sheet.height += size;
    }
    sheet.texels.resize(static_cast<size_t>(sheet.width) * static_cast<size_t>(sheet.height));
    add_cursor(sheet, normal, 0);
    add_cursor(sheet, hover, side);
    return sheet;
}

} // namespace df::level
