// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <string_view>

using Rgba8 = std::array<uint8_t, 4>;
struct PromptImage {
    static constexpr int height = 13;
    static constexpr int max_width = 37;
    int width = 0;
    std::array<Rgba8, max_width * height> pixels{};
};

uint32_t prompt_glyph(unsigned char c);
PromptImage steel_cap(std::string_view label);
// Blit to a tightly packed RGBA8 surface, clipping against every edge.
bool blit_prompt(const PromptImage &image, std::span<Rgba8> pixels, int width, int height, int x,
                 int y);
