// SPDX-License-Identifier: GPL-3.0-or-later
#include "qpm.h"
#include <algorithm>
#include <array>
#include <bit>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace df::qpm {
namespace {

constexpr size_t kScanBytes = 128;
constexpr size_t kLineCount = 3;
constexpr size_t kDimensionDigits = 4;
constexpr size_t kLevelDigits = 2;
constexpr uint32_t kMaxDimension = 4096;
constexpr uint32_t kPaletteColors = 256;
constexpr size_t kIndexedOptions = 3;
constexpr size_t kMippedOptions = 4;
constexpr size_t kLevelOption = 3;
constexpr const char *kBadHeader = "Invalid QPM dimensions or type";
/** The largest channel value, which starts every options line. */
constexpr const char *kHeaderTerminator = "255";

/** Reads the three header lines and moves the position past them. */
std::array<std::string, kLineCount> read_lines(std::span<const uint8_t> data, size_t &pos) {
    const size_t scan_limit = std::min<size_t>(data.size(), kScanBytes);
    std::array<std::string, kLineCount> lines;
    for (std::string &line : lines) {
        size_t nl = pos;
        while (nl < scan_limit && data[nl] != '\n') {
            ++nl;
        }
        if (nl >= scan_limit) {
            throw std::runtime_error("Truncated QPM header");
        }
        line.assign(data.begin() + static_cast<std::ptrdiff_t>(pos),
                    data.begin() + static_cast<std::ptrdiff_t>(nl));
        pos = nl + 1;
    }
    return lines;
}

/** True when the text is one to the given count of decimal digits. */
bool only_decimal(const std::string &s, size_t max_len) {
    return !s.empty() && s.size() <= max_len &&
           std::all_of(s.begin(), s.end(), [](unsigned char c) { return c >= '0' && c <= '9'; });
}

/** Splits a line at its blanks. */
std::vector<std::string> split_words(const std::string &line) {
    std::istringstream in(line);
    std::vector<std::string> words;
    std::string word;
    while (in >> word) {
        words.push_back(word);
    }
    return words;
}

/** Reads the width and height of the dimensions line. Throws on any other shape. */
void parse_dimensions(const std::string &line, Texture &texture) {
    const std::vector<std::string> words = split_words(line);
    if (words.size() != 2 || !only_decimal(words[0], kDimensionDigits) ||
        !only_decimal(words[1], kDimensionDigits)) {
        throw std::runtime_error(kBadHeader);
    }
    texture.width = static_cast<uint32_t>(std::stoul(words[0]));
    texture.height = static_cast<uint32_t>(std::stoul(words[1]));
    const bool bad_width = texture.width == 0 || texture.width > kMaxDimension;
    const bool bad_height = texture.height == 0 || texture.height > kMaxDimension;
    if (bad_width || bad_height) {
        throw std::runtime_error("QPM dimensions exceed archive limits");
    }
}

/** Reads the level and color counts from the options line of a texture of the given type. */
void parse_options(const std::string &magic, const std::vector<std::string> &opts,
                   Texture &texture) {
    if (magic == "Q6") {
        if (opts.size() != 1 || opts[0] != kHeaderTerminator) {
            throw std::runtime_error("Invalid Q6 header");
        }
        return;
    }
    const size_t want = magic == "M8" ? kMippedOptions : kIndexedOptions;
    const bool malformed = opts.size() != want || opts[0] != kHeaderTerminator || opts[1] != "v";
    if (malformed || opts[2] != std::to_string(kPaletteColors)) {
        throw std::runtime_error("Invalid indexed QPM header");
    }
    texture.colors = kPaletteColors;
    if (magic != "M8") {
        return;
    }
    if (!only_decimal(opts[kLevelOption], kLevelDigits)) {
        throw std::runtime_error("Invalid M8 level count");
    }
    texture.levels = static_cast<uint32_t>(std::stoul(opts[kLevelOption]));
}

/** The byte count of every mip level that the header promises. */
size_t pixel_bytes(const Texture &texture) {
    const size_t each = texture.colors ? 1u : kColorBytes;
    size_t total = 0;
    for (uint32_t i = 0; i < texture.levels; ++i) {
        total += static_cast<size_t>(texture.width >> i) *
                 static_cast<size_t>(texture.height >> i) * each;
    }
    return total;
}

} // namespace

Texture parse(std::span<const uint8_t> data) {
    Texture texture;
    size_t pos = 0;
    const auto lines = read_lines(data, pos);
    const std::string &magic = lines[0];
    if (magic != "Q8" && magic != "M8" && magic != "Q6") {
        throw std::runtime_error(kBadHeader);
    }
    parse_dimensions(lines[1], texture);
    parse_options(magic, split_words(lines[2]), texture);
    // The scan of the lines ends long before the count passes a byte.
    texture.blanks = static_cast<uint8_t>(lines[2].size() - (lines[2].find_last_not_of(' ') + 1));
    const auto most = std::bit_width(std::min(texture.width, texture.height));
    if (texture.levels == 0 || texture.levels > static_cast<uint32_t>(most)) {
        throw std::runtime_error("QPM mip levels exceed the image");
    }
    const size_t palette = size_t{texture.colors} * kColorBytes;
    if (data.size() - pos != palette + pixel_bytes(texture)) {
        throw std::runtime_error("QPM pixel or CLUT length differs from header");
    }
    texture.palette = data.subspan(pos, palette);
    texture.pixels = data.subspan(pos + palette);
    return texture;
}

} // namespace df::qpm
