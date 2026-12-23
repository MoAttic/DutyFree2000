// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <string_view>

/** How many channels one pixel has: red, green, blue and alpha. */
inline constexpr size_t kPixelChannels = 4;
/** One RGBA pixel, a byte per channel in memory order. */
using Rgba8 = std::array<uint8_t, kPixelChannels>;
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
/** A tightly packed RGBA8 surface of a width and height that a prompt is blitted onto. */
struct PromptSurface {
    std::span<Rgba8> pixels;
    int width;
    int height;
};
/** Blits to a surface at a position, clipping against every edge. False on a bad size. */
bool blit_prompt(const PromptImage &image, const PromptSurface &surface, int x, int y);
