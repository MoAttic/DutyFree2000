// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui_steel_caps.h"
#include <algorithm>

uint32_t prompt_glyph(unsigned char c) {
    static constexpr uint32_t letters[] = {
        0x0e8fe31, 0x1e8fa3e, 0x0f8420f, 0x1e8c63e, 0x1f87a1f, 0x1f87a10, 0x0f85e2f,
        0x118fe31, 0x1f2109f, 0x042126c, 0x1197261, 0x108421f, 0x11dd631, 0x11cd671,
        0x0e8c62e, 0x1e8fa10, 0x0e8d64d, 0x1e8fa51, 0x0f8383e, 0x1f21084, 0x118c62e,
        0x118c544, 0x118d771, 0x1151151, 0x1151084, 0x1f1111f};
    static constexpr uint32_t digits[] = {0x0e9d72e, 0x064211f, 0x0e8889f, 0x1e0b83e, 0x1197c21,
                                          0x1f8783e, 0x0f87e2e, 0x1f11108, 0x0e8ba2e, 0x0e8fc3e};
    if (c >= 'a' && c <= 'z')
        c -= 'a' - 'A';
    if (c >= 'A' && c <= 'Z')
        return letters[c - 'A'];
    if (c >= '0' && c <= '9')
        return digits[c - '0'];
    switch (c) {
    case '-':
        return 0x0007c00;
    case '.':
        return 0x0000004;
    case '<':
        return 0x0444104;
    case '>':
        return 0x0410444;
    case '?':
        return 0x0e89a04;
    default:
        return 0;
    }
}

namespace {
constexpr Rgba8 steel_pixel(int y, bool rim) {
    if (rim || y == 0 || y == PromptImage::height - 1)
        return {25, 29, 33, 255};
    if (y == 1)
        return {169, 183, 193, 255};
    if (y >= 10)
        return {41, 48, 54, 255};
    const auto gray = static_cast<uint8_t>(111 - 5 * y);
    return {gray, uint8_t(gray + 10), uint8_t(gray + 17), 255};
}

constexpr auto cap_slice(int width, int outside) {
    std::array<Rgba8, 4 * PromptImage::height> pixels{};
    for (int y = 0; y < PromptImage::height; ++y)
        for (int x = 0; x < width; ++x) {
            if (x == outside && (y == 0 || y == PromptImage::height - 1))
                continue;
            pixels[y * width + x] = steel_pixel(y, x == outside);
        }
    return pixels;
}
constexpr auto cap_left = cap_slice(4, 0);
constexpr auto cap_middle = cap_slice(1, -1);
constexpr auto cap_right = cap_slice(4, 3);
} // namespace

PromptImage steel_cap(std::string_view label) {
    label = label.substr(0, 5);
    PromptImage image;
    const int middle = label.empty() ? 1 : int(label.size()) * 6 - 1;
    image.width = 8 + middle;
    for (int y = 0; y < image.height; ++y) {
        auto row = image.pixels.begin() + y * image.width;
        std::copy_n(cap_left.begin() + y * 4, 4, row);
        std::fill_n(row + 4, middle, cap_middle[y]);
        std::copy_n(cap_right.begin() + y * 4, 4, row + 4 + middle);
    }
    const auto draw_label = [&](int top, Rgba8 color) {
        for (size_t i = 0; i < label.size(); ++i) {
            auto glyph = prompt_glyph(label[i]);
            if (!glyph && label[i] != ' ')
                glyph = prompt_glyph('?');
            for (int y = 0; y < 5; ++y)
                for (int x = 0; x < 5; ++x)
                    if (glyph & (1u << (24 - y * 5 - x)))
                        image.pixels[(y + top) * image.width + 4 + 6 * i + x] = color;
        }
    };
    draw_label(4, {30, 34, 37, 255});
    draw_label(3, {239, 240, 229, 255});
    return image;
}

bool blit_prompt(const PromptImage &image, std::span<Rgba8> pixels, int width, int height, int x,
                 int y) {
    if (width <= 0 || height <= 0 || size_t(height) > pixels.size() / width || image.width <= 0 ||
        image.width > image.max_width)
        return false;
    for (int sy = 0; sy < image.height; ++sy) {
        const int64_t dy = int64_t(y) + sy;
        if (dy < 0 || dy >= height)
            continue;
        for (int sx = 0; sx < image.width; ++sx) {
            const int64_t dx = int64_t(x) + sx;
            const auto pixel = image.pixels[sy * image.width + sx];
            if (dx >= 0 && dx < width && pixel[3])
                pixels[size_t(dy) * width + dx] = pixel;
        }
    }
    return true;
}
