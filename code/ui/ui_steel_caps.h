// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <string_view>

/** One RGBA pixel, a byte per channel in memory order. */
using Rgba8 = std::array<uint8_t, 4>;
/** A button prompt image: its width and its pixels in a fixed size cell. */
struct PromptImage {
    static constexpr int height = 13;
    static constexpr int max_width = 37;
    int width = 0;
    std::array<Rgba8, static_cast<size_t>(max_width) * static_cast<size_t>(height)> pixels{};
};

/** The five by five bitmap of a character, one bit per pixel, zero for an unknown character. */
uint32_t prompt_glyph(unsigned char c);
/** Draws a steel keycap with up to five characters of label. */
PromptImage steel_cap(std::string_view label);
/** Blits to a tightly packed RGBA8 surface, clipping against every edge. False on a bad size. */
bool blit_prompt(const PromptImage &image, std::span<Rgba8> pixels, int width, int height, int x,
                 int y);
