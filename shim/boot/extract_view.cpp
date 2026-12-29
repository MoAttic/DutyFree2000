// SPDX-License-Identifier: GPL-3.0-or-later
#include "extract_view.h"
#include <SDL3/SDL_events.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <string_view>
extern "C" {
#include <motech/font.h>
#include <motech/wordmark.h>
}

namespace dfs::intake {
namespace {
/** The green of the bar and of the prompt once the game takes over. */
constexpr float kAccentRed = 0.27f, kAccentGreen = 0.83f, kAccentBlue = 0.38f;
constexpr MoTechExtractColor kAccent{kAccentRed, kAccentGreen, kAccentBlue, 1.0f};
/** The height of a capital letter of a line, as a part of the size of the line. */
constexpr float kCapHeight = 0.7f;
/** The value of a distance field on an edge and from the edge to its end. */
constexpr float kEdge = 128.0f, kSpan = 127.0f;
constexpr float kByte = 255.0f;
constexpr uint32_t kGreenShift = 8, kBlueShift = 16, kAlphaShift = 24;
constexpr uint32_t kOpaque = 0xff000000u, kByteMask = 0xffu;

/** One channel of a pixel, 0 to 255. */
float channel(uint32_t pixel, uint32_t shift) {
    return static_cast<float>((pixel >> shift) & kByteMask);
}

/** A channel from 0 to 255 out of a value that may stray by rounding. */
uint32_t byte_of(float value) {
    return static_cast<uint32_t>(std::lround(std::clamp(value, 0.0f, kByte)));
}

/** Lays a color over one pixel as far as the pixel is covered. */
void blend(Canvas &canvas, int x, int y, const MoTechExtractColor &color, float coverage) {
    const float alpha = std::clamp(color.a * coverage, 0.0f, 1.0f);
    if (alpha <= 0.0f) {
        return;
    }
    uint32_t &pixel = canvas.pixels[static_cast<size_t>(y) * static_cast<size_t>(canvas.width) +
                                    static_cast<size_t>(x)];
    const auto mix = [&](float over, uint32_t shift) {
        return byte_of(over * kByte * alpha + channel(pixel, shift) * (1.0f - alpha)) << shift;
    };
    pixel = kOpaque | mix(color.r, 0) | mix(color.g, kGreenShift) | mix(color.b, kBlueShift);
}

/** A place on the canvas. */
struct Point {
    float x, y;
};

/** The sides of a part of the canvas. */
struct Bounds {
    float left, top, right, bottom;
};

/** Calls a painter with the center of every pixel of the canvas inside some bounds. */
template <class Painter>
void each_pixel(const Canvas &canvas, const Bounds &bounds, Painter &&painter) {
    const int from_x = std::max(static_cast<int>(std::floor(bounds.left)), 0);
    const int from_y = std::max(static_cast<int>(std::floor(bounds.top)), 0);
    const int to_x = std::min(static_cast<int>(std::ceil(bounds.right)), canvas.width);
    const int to_y = std::min(static_cast<int>(std::ceil(bounds.bottom)), canvas.height);
    for (int y = from_y; y < to_y; ++y) {
        for (int x = from_x; x < to_x; ++x) {
            painter(x, y, static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f);
        }
    }
}

/** How far a pixel reaches into a span of an axis, 0 to 1. */
float overlap(float center, float from, float to) {
    return std::clamp(std::min(to, center + 0.5f) - std::max(from, center - 0.5f), 0.0f, 1.0f);
}

/** Fills a rectangle with smooth sides. */
void fill(Canvas &canvas, const MoTechRect &box, const MoTechExtractColor &color) {
    const float right = box.x + box.w, bottom = box.y + box.h;
    each_pixel(canvas, {box.x, box.y, right, bottom}, [&](int x, int y, float cx, float cy) {
        blend(canvas, x, y, color, overlap(cx, box.x, right) * overlap(cy, box.y, bottom));
    });
}

/** The distance of a place from a segment. */
float distance_to(Point at, Point from, Point to) {
    const float dx = to.x - from.x, dy = to.y - from.y;
    const float length = dx * dx + dy * dy;
    const float along =
        length > 0 ? std::clamp(((at.x - from.x) * dx + (at.y - from.y) * dy) / length, 0.0f, 1.0f)
                   : 0.0f;
    return std::hypot(at.x - from.x - along * dx, at.y - from.y - along * dy);
}

/** Draws the two strokes of a check mark. */
void stroke(Canvas &canvas, const MoTechExtractMark &mark) {
    const float half = mark.width / 2;
    const auto [left, right] = std::minmax_element(std::begin(mark.x), std::end(mark.x));
    const auto [top, bottom] = std::minmax_element(std::begin(mark.y), std::end(mark.y));
    const Bounds bounds{*left - mark.width, *top - mark.width, *right + mark.width,
                        *bottom + mark.width};
    const Point first{mark.x[0], mark.y[0]}, elbow{mark.x[1], mark.y[1]},
        last{mark.x[2], mark.y[2]};
    each_pixel(canvas, bounds, [&](int x, int y, float cx, float cy) {
        const float near =
            std::min(distance_to({cx, cy}, first, elbow), distance_to({cx, cy}, elbow, last));
        blend(canvas, x, y, mark.color, std::clamp(half - near + 0.5f, 0.0f, 1.0f));
    });
}

/** A grid of one byte values. */
struct Field {
    const uint8_t *values;
    int width, height;
    /** The value at a place in the grid, held at its sides. */
    float at(int x, int y) const {
        x = std::clamp(x, 0, width - 1);
        y = std::clamp(y, 0, height - 1);
        return values[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)];
    }
    /** The value between the four nearest places. */
    float between(float x, float y) const {
        const float left = std::floor(x - 0.5f), top = std::floor(y - 0.5f);
        const float px = x - 0.5f - left, py = y - 0.5f - top;
        const int ix = static_cast<int>(left), iy = static_cast<int>(top);
        const float upper = at(ix, iy) * (1 - px) + at(ix + 1, iy) * px;
        const float lower = at(ix, iy + 1) * (1 - px) + at(ix + 1, iy + 1) * px;
        return upper * (1 - py) + lower * py;
    }
};

/** Draws a part of a distance field, whose edge is range pixels from its ends on the canvas. */
void draw_field(Canvas &canvas, const Field &field, const MoTechFontQuad &quad, float range,
                const MoTechExtractColor &color) {
    const float width = quad.x1 - quad.x0, height = quad.y1 - quad.y0;
    if (width <= 0 || height <= 0) {
        return;
    }
    const Bounds bounds{quad.x0, quad.y0, quad.x1, quad.y1};
    each_pixel(canvas, bounds, [&](int x, int y, float cx, float cy) {
        const float u = quad.u0 + (quad.u1 - quad.u0) * (cx - quad.x0) / width;
        const float v = quad.v0 + (quad.v1 - quad.v0) * (cy - quad.y0) / height;
        const float value = field.between(u * static_cast<float>(field.width),
                                          v * static_cast<float>(field.height));
        const float inside = (value - kEdge) / kSpan * range;
        blend(canvas, x, y, color, std::clamp(inside + 0.5f, 0.0f, 1.0f));
    });
}

/** Draws a line in the built in font of MoTech. */
void write_built_in(Canvas &canvas, const MoTechExtractLine &line) {
    float width = 0;
    std::array<MoTechFontQuad, MOTECH_EXTRACT_TEXT_CAP> quads{};
    size_t count = 0;
    if (motech_font_measure(line.text, line.size, &width) != MOTECH_OK) {
        throw std::logic_error("The built in font cannot measure a line");
    }
    const float x = line.centered ? line.x - width / 2 : line.x;
    if (motech_font_layout(line.text, {line.size, x, line.baseline_y}, quads.data(), quads.size(),
                           &count) != MOTECH_OK) {
        throw std::logic_error("The built in font cannot lay out a line");
    }
    const Field atlas{motech_font_atlas(), MOTECH_FONT_ATLAS_W, MOTECH_FONT_ATLAS_H};
    for (size_t i = 0; i < count; ++i) {
        draw_field(canvas, atlas, quads[i], motech_font_sdf_range(line.size), line.color);
    }
}

/** The letter of a character. font07 keeps the percent sign in the place of the dollar sign and
 *  holds no dollar sign. */
const df::level::LetterRecord &letter_of(const df::level::LetterTable &table, char ch) {
    char stored = ch;
    if (ch == '%') {
        stored = '$';
    } else if (ch == '$') {
        stored = '?';
    }
    return table.letters[static_cast<size_t>(stored - dfs::sys::kFirstLetter)];
}

/** How far the pen moves after a letter, in texels. The game draws a space without its spacing. */
int advance_of(const df::level::LetterTable &table, const df::level::LetterRecord &letter,
               const df::level::LetterRecord *next) {
    if (&letter == table.letters.data()) {
        return letter.width;
    }
    if (next == nullptr) {
        return letter.width + letter.bearing;
    }
    const size_t pair = letter.row * dfs::sys::kKernSide + next->column;
    const int kern = pair < table.kerning.size() ? table.kerning[pair] : 0;
    return letter.width + letter.bearing + kern;
}

/** Walks the letters of a text with the place of each, in texels, and answers the width. */
template <class Visit>
int walk(const df::level::LetterTable &table, std::string_view text, Visit &&visit) {
    int x = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        const auto &letter = letter_of(table, text[i]);
        const auto *next = i + 1 < text.size() ? &letter_of(table, text[i + 1]) : nullptr;
        visit(letter, x);
        x += advance_of(table, letter, next);
    }
    return x;
}

/** Draws one letter of the font of the disc at a place, its texels as wide and as high as given. */
void draw_letter(Canvas &canvas, const dfs::sys::MenuImage &sheet,
                 const df::level::LetterRecord &letter, const MoTechRect &box,
                 const MoTechExtractColor &color) {
    const bool empty = letter.width <= 0 || letter.height <= 0;
    const bool before = letter.x < 0 || letter.y < 0;
    const bool past =
        letter.x + letter.width > sheet.width || letter.y + letter.height > sheet.height;
    if (empty || before || past) {
        return;
    }
    const auto alpha = [&](int x, int y) {
        const bool below = x < 0 || y < 0;
        const bool above = x >= letter.width || y >= letter.height;
        if (below || above) {
            return 0.0f;
        }
        const auto at = static_cast<size_t>(letter.y + y) * static_cast<size_t>(sheet.width) +
                        static_cast<size_t>(letter.x + x);
        return channel(sheet.texels[at], kAlphaShift) / kByte;
    };
    const Bounds bounds{box.x, box.y, box.x + box.w, box.y + box.h};
    each_pixel(canvas, bounds, [&](int x, int y, float cx, float cy) {
        const float tx = (cx - box.x) / box.w * static_cast<float>(letter.width) - 0.5f;
        const float ty = (cy - box.y) / box.h * static_cast<float>(letter.height) - 0.5f;
        const int ix = static_cast<int>(std::floor(tx));
        const int iy = static_cast<int>(std::floor(ty));
        const float px = tx - static_cast<float>(ix), py = ty - static_cast<float>(iy);
        const float upper = alpha(ix, iy) * (1 - px) + alpha(ix + 1, iy) * px;
        const float lower = alpha(ix, iy + 1) * (1 - px) + alpha(ix + 1, iy + 1) * px;
        blend(canvas, x, y, color, upper * (1 - py) + lower * py);
    });
}

/** Draws a line in the font of the disc. Its texels are higher than wide, as the game draws them.
 */
void write_game(Canvas &canvas, const GameFont &font, const MoTechExtractLine &line) {
    const auto &capital = letter_of(font.letters, 'H');
    if (capital.height <= 0) {
        throw std::logic_error("The font of the disc has no capital letters");
    }
    const float across =
        kCapHeight * line.size / (static_cast<float>(capital.height) * dfs::sys::kMenuLine);
    const float down = across * dfs::sys::kMenuLine;
    const std::string_view text(line.text);
    const int width = walk(font.letters, text, [](const df::level::LetterRecord &, int) {});
    const float left = line.centered ? line.x - static_cast<float>(width) * across / 2 : line.x;
    // The baseline of the font is the foot of its capital H.
    const int foot = capital.down + capital.height;
    walk(font.letters, text, [&](const df::level::LetterRecord &letter, int at) {
        // The first letter is the space. Its place in the texture is not blank and is never drawn.
        if (&letter == font.letters.letters.data()) {
            return;
        }
        const MoTechRect box{left + static_cast<float>(at) * across,
                             line.baseline_y - static_cast<float>(foot - letter.down) * down,
                             static_cast<float>(letter.width) * across,
                             static_cast<float>(letter.height) * down};
        draw_letter(canvas, font.sheet, letter, box, line.color);
    });
}

/** Draws one part of the wordmark. */
void draw_wordmark(Canvas &canvas, const MoTechExtractQuad &part) {
    const float texels = (part.u1 - part.u0) * MOTECH_WORDMARK_ATLAS_W;
    if (texels <= 0) {
        return;
    }
    const Field atlas{motech_wordmark_atlas(), MOTECH_WORDMARK_ATLAS_W, MOTECH_WORDMARK_ATLAS_H};
    const MoTechFontQuad quad{
        part.dst.x, part.dst.y, part.dst.x + part.dst.w, part.dst.y + part.dst.h, part.u0, part.v0,
        part.u1,    part.v1};
    draw_field(canvas, atlas, quad, MOTECH_WORDMARK_SPREAD * part.dst.w / texels, part.color);
}
} // namespace

MoTechExtractTheme game_theme() {
    return {kGameFontId, kAccent, false};
}

MoTechExtractProgress to_progress(const installer::Report &report) {
    if (report.activity == installer::Activity::Writing) {
        return {MOTECH_EXTRACT_WRITING, report.file.c_str(), 0, 0, report.rate, report.fraction};
    }
    return {MOTECH_EXTRACT_UNPACKING, report.file.c_str(), report.done, report.total, 0,
            report.fraction};
}

bool is_press(const SDL_Event &event) {
    switch (event.type) {
    case SDL_EVENT_KEY_DOWN:
        return !event.key.repeat;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_FINGER_DOWN:
        return true;
    default:
        return false;
    }
}

void paint(const MoTechExtractFrame &frame, const GameFont *font, Canvas &canvas) {
    const uint32_t ground = kOpaque | byte_of(frame.background.r * kByte) |
                            byte_of(frame.background.g * kByte) << kGreenShift |
                            byte_of(frame.background.b * kByte) << kBlueShift;
    canvas.pixels.assign(static_cast<size_t>(canvas.width) * static_cast<size_t>(canvas.height),
                         ground);
    fill(canvas, frame.track, frame.track_color);
    fill(canvas, frame.fill, frame.fill_color);
    for (size_t i = 0; i < frame.mark_count; ++i) {
        stroke(canvas, frame.marks[i]);
    }
    const bool built_in = frame.font == MOTECH_EXTRACT_BUILTIN_FONT;
    const bool read = frame.font == kGameFontId && font != nullptr;
    if (!built_in && !read) {
        throw std::logic_error("A frame asks for a font that is not read");
    }
    for (size_t i = 0; i < frame.line_count; ++i) {
        if (built_in) {
            write_built_in(canvas, frame.lines[i]);
        } else {
            write_game(canvas, *font, frame.lines[i]);
        }
    }
    for (const MoTechExtractQuad &part : frame.wordmark) {
        draw_wordmark(canvas, part);
    }
}

} // namespace dfs::intake
