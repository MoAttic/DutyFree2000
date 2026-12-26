// SPDX-License-Identifier: GPL-3.0-or-later
// The steel keycap prompts and the five by five font they are lettered with.
#include "ui_steel_caps.h"
#include <algorithm>
#include <cstddef>

namespace {
constexpr int kGlyphSide = 5;
constexpr int kGlyphAdvance = 6;
constexpr int kCapEdge = 4;
constexpr int kCapLabelShadowTop = 4;
constexpr int kCapLabelTop = 3;
constexpr int kCapPadding = 8;
constexpr size_t kMaxLabelChars = 5;
constexpr int kRimRow = 1;
constexpr int kSteelBottomRows = 10;
constexpr int kSteelGrayTop = 111;
constexpr int kSteelGrayStep = 5;
constexpr int kSteelGreenLift = 10;
constexpr int kSteelBlueLift = 17;
constexpr uint8_t kOpaqueAlpha = 255;
constexpr size_t kAlphaIndex = kPixelChannels - 1;
constexpr Rgba8 kCapOutline = {25, 29, 33, 255};
constexpr Rgba8 kCapHighlight = {169, 183, 193, 255};
constexpr Rgba8 kCapLowerBody = {41, 48, 54, 255};
constexpr Rgba8 kLabelShadow = {30, 34, 37, 255};
constexpr Rgba8 kLabelInk = {0xEF, 0xF0, 0xE5, 0xFF};

/** A character bitmap: five rows of five bits, the top left pixel in the highest bit. */
struct GlyphEntry {
    char character;
    uint32_t bits;
};

constexpr std::array<uint32_t, 26> kLetters = {
    0x0e8fe31, 0x1e8fa3e, 0x0f8420f, 0x1e8c63e, 0x1f87a1f, 0x1f87a10, 0x0f85e2f,
    0x118fe31, 0x1f2109f, 0x042126c, 0x1197261, 0x108421f, 0x11dd631, 0x11cd671,
    0x0e8c62e, 0x1e8fa10, 0x0e8d64d, 0x1e8fa51, 0x0f8383e, 0x1f21084, 0x118c62e,
    0x118c544, 0x118d771, 0x1151151, 0x1151084, 0x1f1111f};
constexpr std::array<uint32_t, 10> kDigits = {0x0e9d72e, 0x064211f, 0x0e8889f, 0x1e0b83e,
                                              0x1197c21, 0x1f8783e, 0x0f87e2e, 0x1f11108,
                                              0x0e8ba2e, 0x0e8fc3e};
constexpr std::array<GlyphEntry, 5> kPunctuation = {
    {{'-', 0x0007c00}, {'.', 0x0000004}, {'<', 0x0444104}, {'>', 0x0410444}, {'?', 0x0e89a04}}};

/** One pixel of a cap's column at a row: the rim, the top highlight, the gradient or the base. */
constexpr Rgba8 steel_pixel(int y, bool rim) {
    if (rim || y == 0 || y == PromptImage::height - 1) {
        return kCapOutline;
    }
    if (y == kRimRow) {
        return kCapHighlight;
    }
    if (y >= kSteelBottomRows) {
        return kCapLowerBody;
    }
    const auto gray = static_cast<uint8_t>(kSteelGrayTop - kSteelGrayStep * y);
    return {gray, static_cast<uint8_t>(gray + kSteelGreenLift),
            static_cast<uint8_t>(gray + kSteelBlueLift), kOpaqueAlpha};
}

/** Builds the pixels of a cap slice of a width with the rim at the outside column. */
constexpr auto cap_slice(int width, int outside) {
    std::array<Rgba8, static_cast<size_t>(kCapEdge) * static_cast<size_t>(PromptImage::height)>
        pixels{};
    for (int y = 0; y < PromptImage::height; ++y) {
        for (int x = 0; x < width; ++x) {
            const bool end_row = y == 0 || y == PromptImage::height - 1;
            if (x == outside && end_row) {
                continue;
            }
            pixels[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)] =
                steel_pixel(y, x == outside);
        }
    }
    return pixels;
}
constexpr auto cap_left = cap_slice(kCapEdge, 0);
constexpr auto cap_middle = cap_slice(1, -1);
constexpr auto cap_right = cap_slice(kCapEdge, kCapEdge - 1);

/** Draws the label of a cap in one color with its top row at a given pixel row. */
void draw_label(PromptImage &image, std::string_view label, int top, const Rgba8 &color) {
    for (size_t i = 0; i < label.size(); ++i) {
        auto glyph = prompt_glyph(static_cast<unsigned char>(label[i]));
        if (glyph == 0 && label[i] != ' ') {
            glyph = prompt_glyph('?');
        }
        for (int y = 0; y < kGlyphSide; ++y) {
            for (int x = 0; x < kGlyphSide; ++x) {
                const int bit = kGlyphSide * kGlyphSide - 1 - (y * kGlyphSide + x);
                if ((glyph & (1u << bit)) != 0u) {
                    const size_t column =
                        static_cast<size_t>(kCapEdge) + kGlyphAdvance * i + static_cast<size_t>(x);
                    image.pixels[static_cast<size_t>(y + top) * static_cast<size_t>(image.width) +
                                 column] = color;
                }
            }
        }
    }
}
} // namespace

uint32_t prompt_glyph(unsigned char c) {
    if (c >= 'a' && c <= 'z') {
        c = static_cast<unsigned char>(c - ('a' - 'A'));
    }
    if (c >= 'A' && c <= 'Z') {
        return kLetters[static_cast<size_t>(c - 'A')];
    }
    if (c >= '0' && c <= '9') {
        return kDigits[static_cast<size_t>(c - '0')];
    }
    for (const GlyphEntry &entry : kPunctuation) {
        if (static_cast<unsigned char>(entry.character) == c) {
            return entry.bits;
        }
    }
    return 0;
}

PromptImage steel_cap(std::string_view label) {
    label = label.substr(0, kMaxLabelChars);
    PromptImage image;
    const int middle = label.empty() ? 1 : static_cast<int>(label.size()) * kGlyphAdvance - 1;
    image.width = kCapPadding + middle;
    for (int y = 0; y < image.height; ++y) {
        const auto line = static_cast<std::ptrdiff_t>(y);
        auto row = image.pixels.begin() + line * image.width;
        std::copy_n(cap_left.begin() + line * kCapEdge, kCapEdge, row);
        std::fill_n(row + kCapEdge, middle, cap_middle[static_cast<size_t>(y)]);
        std::copy_n(cap_right.begin() + line * kCapEdge, kCapEdge, row + kCapEdge + middle);
    }
    draw_label(image, label, kCapLabelShadowTop, kLabelShadow);
    draw_label(image, label, kCapLabelTop, kLabelInk);
    return image;
}

bool blit_prompt(const PromptImage &image, const PromptSurface &surface, int x, int y) {
    const auto [pixels, width, height] = surface;
    const bool no_surface = width <= 0 || height <= 0;
    const bool bad_image = image.width <= 0 || image.width > image.max_width;
    if (no_surface || static_cast<size_t>(height) > pixels.size() / static_cast<size_t>(width) ||
        bad_image) {
        return false;
    }
    for (int sy = 0; sy < image.height; ++sy) {
        const int64_t dy = int64_t(y) + sy;
        if (dy < 0 || dy >= height) {
            continue;
        }
        for (int sx = 0; sx < image.width; ++sx) {
            const int64_t dx = int64_t(x) + sx;
            const auto pixel =
                image.pixels[static_cast<size_t>(sy) * static_cast<size_t>(image.width) +
                             static_cast<size_t>(sx)];
            if (dx >= 0 && dx < width && pixel[kAlphaIndex] != 0) {
                pixels[static_cast<size_t>(dy) * static_cast<size_t>(width) +
                       static_cast<size_t>(dx)] = pixel;
            }
        }
    }
    return true;
}
