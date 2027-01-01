// SPDX-License-Identifier: GPL-3.0-or-later
// The hidden bytes of a picture start with the checksum of its pixels, so a changed picture is told
// from one of the disc. Then comes the count of blanks that end the header of the texture. After
// it, an indexed texture has its palette and the indices of the smaller levels, and the indices of
// the largest too when the picture alone cannot give them. A direct texture has the alpha of every
// pixel, and only when one is above opaque.
#include "texture_png.h"
#include "bytes.h"
#include "p4ck.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>

namespace df::level {
namespace {
constexpr size_t kAlpha = 3;
constexpr uint32_t kOpaque = 128, kByteMost = 255;
constexpr size_t kPaletteColors = 256;
constexpr size_t kPaletteBytes = kPaletteColors * qpm::kColorBytes;
constexpr const char *kDamaged = "The hidden bytes of the picture are damaged";

/** One color with its alpha. */
using Color = std::array<uint8_t, qpm::kColorBytes>;

/** Colors in rows. */
struct Level {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<Color> colors;
};

/** The color at a place of the bytes. */
Color color_at(std::span<const uint8_t> bytes, size_t index) {
    Color color{};
    std::memcpy(color.data(), bytes.subspan(index * color.size(), color.size()).data(),
                color.size());
    return color;
}

/** A color of the disc as the picture shows it. */
Color shown(Color color) {
    const uint32_t alpha = (color[kAlpha] * kByteMost + kOpaque / 2) / kOpaque;
    color[kAlpha] = static_cast<uint8_t>(std::min(alpha, kByteMost));
    return color;
}

/** A color of a picture as the GS takes it. */
Color drawn(Color color) {
    color[kAlpha] = static_cast<uint8_t>((color[kAlpha] * kOpaque + kByteMost / 2) / kByteMost);
    return color;
}

/** For each color of a palette, the first one that looks the same in the picture. */
std::array<uint8_t, kPaletteColors> first_alike(std::span<const uint8_t> palette) {
    std::map<Color, uint8_t> seen;
    std::array<uint8_t, kPaletteColors> first{};
    for (size_t i = 0; i < first.size(); ++i) {
        const auto index = static_cast<uint8_t>(i);
        first[i] = seen.try_emplace(shown(color_at(palette, i)), index).first->second;
    }
    return first;
}

/** Tells whether the picture alone cannot say which index a pixel has. */
bool ambiguous(std::span<const uint8_t> palette, std::span<const uint8_t> indices) {
    const auto first = first_alike(palette);
    return std::ranges::any_of(indices, [&](uint8_t index) { return first[index] != index; });
}

/** What the picture of a texture does not show, without the checksum and the blanks. */
std::vector<uint8_t> unseen(const qpm::Texture &texture) {
    std::vector<uint8_t> out;
    const size_t count = size_t{texture.width} * texture.height;
    if (texture.colors != 0) {
        append(out, texture.palette);
        append(out, texture.pixels.subspan(count));
        if (ambiguous(texture.palette, texture.pixels.first(count))) {
            append(out, texture.pixels.first(count));
        }
        return out;
    }
    bool bright = false;
    for (size_t i = 0; i < count; ++i) {
        out.push_back(texture.pixels[i * qpm::kColorBytes + kAlpha]);
        bright = bright || out.back() > kOpaque;
    }
    return bright ? out : std::vector<uint8_t>{};
}

/** The mean of the four colors a pixel of the next level covers. A clear one lends no color. */
Color mean(const Level &from, uint32_t x, uint32_t y) {
    constexpr uint32_t pixels = 4;
    std::array<uint32_t, kAlpha> weighed{}, plain{};
    uint32_t alpha = 0;
    for (uint32_t i = 0; i < pixels; ++i) {
        const size_t row = size_t{y} * 2 + i / 2;
        const size_t at = row * from.width + size_t{x} * 2 + i % 2;
        const Color &color = from.colors[at];
        for (size_t c = 0; c < kAlpha; ++c) {
            weighed[c] += uint32_t{color[c]} * color[kAlpha];
            plain[c] += color[c];
        }
        alpha += color[kAlpha];
    }
    Color out{};
    for (size_t c = 0; c < kAlpha; ++c) {
        out[c] = static_cast<uint8_t>(alpha > 0 ? (weighed[c] + alpha / 2) / alpha
                                                : (plain[c] + pixels / 2) / pixels);
    }
    out[kAlpha] = static_cast<uint8_t>((alpha + pixels / 2) / pixels);
    return out;
}

/** The next smaller level. */
Level halved(const Level &from) {
    Level out{from.width / 2, from.height / 2, {}};
    out.colors.reserve(size_t{out.width} * out.height);
    for (uint32_t y = 0; y < out.height; ++y) {
        for (uint32_t x = 0; x < out.width; ++x) {
            out.colors.push_back(mean(from, x, y));
        }
    }
    return out;
}

/** A color and the pixels that have it. */
using Counted = std::pair<Color, uint32_t>;

/** Colors that become one, and the channel in which they lie furthest apart. */
struct Box {
    std::span<Counted> colors;
    size_t channel = 0;
    int spread = 0;

    /** Measures the colors. */
    explicit Box(std::span<Counted> held) : colors(held) {
        for (size_t c = 0; c < qpm::kColorBytes; ++c) {
            const auto [low, high] = std::ranges::minmax(
                colors, {}, [c](const Counted &counted) { return counted.first[c]; });
            const int apart = high.first[c] - low.first[c];
            if (apart > spread) {
                spread = apart;
                channel = c;
            }
        }
    }
    /** The mean of the colors by their pixels. */
    Color mean_color() const {
        std::array<uint64_t, qpm::kColorBytes> sum{};
        uint64_t pixels = 0;
        for (const auto &[color, count] : colors) {
            for (size_t c = 0; c < sum.size(); ++c) {
                sum[c] += uint64_t{color[c]} * count;
            }
            pixels += count;
        }
        pixels = std::max<uint64_t>(pixels, 1);
        Color out{};
        for (size_t c = 0; c < sum.size(); ++c) {
            out[c] = static_cast<uint8_t>((sum[c] + pixels / 2) / pixels);
        }
        return out;
    }
    /** Cuts the colors where half of the pixels lie on each side. Both sides hold a color. */
    std::pair<Box, Box> cut() const {
        std::ranges::sort(colors, {}, [this](const Counted &counted) {
            return std::pair(counted.first[channel], counted.first);
        });
        uint64_t pixels = 0;
        for (const auto &counted : colors) {
            pixels += counted.second;
        }
        size_t at = 0;
        for (uint64_t before = 0; at + 1 < colors.size() && 2 * before < pixels; ++at) {
            before += colors[at].second;
        }
        return {Box(colors.first(at)), Box(colors.subspan(at))};
    }
};

/** At most 256 colors for a level, which are its own colors when they fit. */
std::vector<Color> palette_for(const Level &level) {
    std::map<Color, uint32_t> counts;
    for (const Color &color : level.colors) {
        ++counts[color];
    }
    std::vector<Counted> colors(counts.begin(), counts.end());
    std::vector<Box> boxes{Box(colors)};
    while (boxes.size() < kPaletteColors) {
        const auto widest = std::ranges::max_element(boxes, {}, &Box::spread);
        if (widest->spread == 0) {
            break;
        }
        const auto [low, high] = widest->cut();
        *widest = low;
        boxes.push_back(high);
    }
    std::vector<Color> palette;
    palette.reserve(boxes.size());
    for (const Box &box : boxes) {
        palette.push_back(box.mean_color());
    }
    return palette;
}

/** The color of a palette that lies nearest to a color. */
uint8_t nearest(const std::vector<Color> &palette, const Color &color) {
    const auto distance = [&color](const Color &other) {
        int sum = 0;
        for (size_t c = 0; c < color.size(); ++c) {
            const int apart = int{color[c]} - int{other[c]};
            sum += apart * apart;
        }
        return sum;
    };
    const auto best = std::ranges::min_element(palette, {}, distance);
    return static_cast<uint8_t>(best - palette.begin());
}

/** The palette and the indices of a changed picture, with new levels. */
std::vector<uint8_t> new_indexed(Level level, uint32_t levels) {
    const std::vector<Color> palette = palette_for(level);
    std::vector<uint8_t> out;
    for (const Color &color : palette) {
        append(out, color);
    }
    out.resize(kPaletteBytes);
    std::map<Color, uint8_t> found;
    for (uint32_t left = levels; left > 0; --left) {
        for (const Color &color : level.colors) {
            const auto [at, fresh] = found.try_emplace(color, uint8_t{0});
            if (fresh) {
                at->second = nearest(palette, color);
            }
            out.push_back(at->second);
        }
        if (left > 1) {
            level = halved(level);
        }
    }
    return out;
}

/** The indices of the smaller levels of a texture. */
size_t smaller_pixels(const png::Picture &picture, uint32_t levels) {
    size_t total = 0;
    for (uint32_t i = 1; i < levels; ++i) {
        total += size_t{picture.width >> i} * (picture.height >> i);
    }
    return total;
}

/** The palette and the indices of a picture of the disc. */
std::vector<uint8_t> old_indexed(const png::Picture &picture, std::span<const uint8_t> hidden,
                                 uint32_t levels) {
    const size_t count = size_t{picture.width} * picture.height;
    const size_t smaller = smaller_pixels(picture, levels);
    const size_t least = kPaletteBytes + smaller;
    if (hidden.size() != least && hidden.size() != least + count) {
        throw std::runtime_error(kDamaged);
    }
    const auto palette = hidden.first(kPaletteBytes);
    std::vector<uint8_t> out(palette.begin(), palette.end());
    if (hidden.size() > least) {
        append(out, hidden.subspan(least));
    } else {
        std::map<Color, uint8_t> index;
        for (size_t i = 0; i < kPaletteColors; ++i) {
            index.try_emplace(shown(color_at(palette, i)), static_cast<uint8_t>(i));
        }
        for (size_t i = 0; i < count; ++i) {
            const auto found = index.find(color_at(picture.rgba, i));
            if (found == index.end()) {
                throw std::runtime_error(kDamaged);
            }
            out.push_back(found->second);
        }
    }
    append(out, hidden.subspan(kPaletteBytes, smaller));
    return out;
}

/** The pixels of a direct texture. hidden holds their alpha, or nothing. */
std::vector<uint8_t> direct(const png::Picture &picture, std::span<const uint8_t> hidden) {
    const size_t count = size_t{picture.width} * picture.height;
    if (!hidden.empty() && hidden.size() != count) {
        throw std::runtime_error(kDamaged);
    }
    std::vector<uint8_t> out;
    for (size_t i = 0; i < count; ++i) {
        Color color = drawn(color_at(picture.rgba, i));
        if (!hidden.empty()) {
            color[kAlpha] = hidden[i];
        }
        append(out, color);
    }
    return out;
}

/** The hidden bytes after their checksum, or nothing when the picture was changed. */
std::span<const uint8_t> trusted(const png::Picture &picture) {
    std::span<const uint8_t> rest = picture.hidden;
    if (rest.empty() || take_number(rest) != p4ck::crc32(picture.rgba)) {
        return {};
    }
    return rest;
}

/** The three text lines of a texture file. */
std::string header_of(const png::Picture &picture, TextureKind kind, uint8_t blanks) {
    std::string magic = "Q6", options = "255";
    if (kind.indexed) {
        magic = kind.levels > 1 ? "M8" : "Q8";
        options += " v 256";
        options += kind.levels > 1 ? " " + std::to_string(kind.levels) : "";
    }
    return magic + "\n" + std::to_string(picture.width) + " " + std::to_string(picture.height) +
           "\n" + options + std::string(blanks, ' ') + "\n";
}
} // namespace

TextureKind kind_of(const qpm::Texture &texture) {
    return {texture.colors != 0, texture.levels};
}

png::Picture picture_of(const qpm::Texture &texture) {
    png::Picture out;
    out.width = texture.width;
    out.height = texture.height;
    const size_t count = size_t{texture.width} * texture.height;
    out.rgba.reserve(count * qpm::kColorBytes);
    for (size_t i = 0; i < count; ++i) {
        append(out.rgba, shown(texture.colors != 0 ? color_at(texture.palette, texture.pixels[i])
                                                   : color_at(texture.pixels, i)));
    }
    const std::vector<uint8_t> rest = unseen(texture);
    if (!rest.empty() || texture.blanks > 0) {
        append(out.hidden, p4ck::crc32(out.rgba));
        append(out.hidden, texture.blanks, 1);
        append(out.hidden, rest);
    }
    return out;
}

std::vector<uint8_t> qpm_of(const png::Picture &picture, TextureKind kind) {
    const auto most =
        static_cast<uint32_t>(std::bit_width(std::min(picture.width, picture.height)));
    if (kind.levels == 0 || kind.levels > (kind.indexed ? most : 1u)) {
        throw std::runtime_error("The picture is too small for its mip levels");
    }
    auto hidden = trusted(picture);
    const auto blanks = static_cast<uint8_t>(hidden.empty() ? 0 : take_number(hidden, 1));
    const std::string header = header_of(picture, kind, blanks);
    std::vector<uint8_t> out(header.begin(), header.end());
    if (!kind.indexed) {
        append(out, direct(picture, hidden));
    } else if (!hidden.empty()) {
        append(out, old_indexed(picture, hidden, kind.levels));
    } else {
        Level level{picture.width, picture.height, {}};
        const size_t count = size_t{picture.width} * picture.height;
        level.colors.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            level.colors.push_back(drawn(color_at(picture.rgba, i)));
        }
        append(out, new_indexed(std::move(level), kind.levels));
    }
    return out;
}

} // namespace df::level
