// SPDX-License-Identifier: GPL-3.0-or-later
/** Made up models for the cursor tests, so that none needs a disc: an object file, a box with a
 * hollow in the size of the brick, and a five sided crystal. */
#pragma once
#include "level/cursor_models.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <numbers>
#include <utility>
#include <vector>

namespace dfs::test {
using Place = std::array<float, 3>;
using Bytes = std::vector<uint8_t>;

/** Appends values and returns where they start. */
template <class T> uint32_t append(Bytes &out, const std::vector<T> &values) {
    const auto at = static_cast<uint32_t>(out.size());
    out.resize(out.size() + values.size() * sizeof(T));
    std::memcpy(out.data() + at, values.data(), values.size() * sizeof(T));
    return at;
}
/** Sets a number of a file. */
inline void set_word(Bytes &out, size_t at, uint32_t value) {
    std::memcpy(out.data() + at, &value, sizeof value);
}

/** An object file whose second part has one strip for each row of corners. */
inline Bytes model_file(const std::vector<std::vector<std::array<float, 3>>> &strips) {
    constexpr uint32_t kPart = 80, kParts = 2;
    std::vector<uint32_t> packets;
    std::vector<float> places, coords;
    std::vector<uint32_t> tints;
    for (const auto &strip : strips) {
        const bool last = &strip == &strips.back();
        packets.insert(packets.end(),
                       {static_cast<uint32_t>(strip.size()) | (last ? 0x8000u : 0u), 0, 0, 0});
        for (const auto &at : strip) {
            places.insert(places.end(), at.begin(), at.end());
            coords.insert(coords.end(), {at[0], 0.25f, 1.0f, 0.0f});
            tints.push_back(0x80ff4080u);
        }
    }
    Bytes out(8);
    const uint32_t first = append(out, packets);
    const std::vector<uint32_t> geometry{
        first, append(out, places), append(out, coords), append(out, tints), 0, 0};
    const uint32_t chunk = append(
        out, std::vector<uint32_t>{0, 0, static_cast<uint32_t>(strips.size()), 0,
                                   static_cast<uint32_t>(tints.size()), 0, 0, 0, 0, 0, 0, ~0u});
    // The list of the textures names one and ends with a negative number.
    set_word(out, 0, append(out, std::vector<uint32_t>{70, 0, 0, 0, ~0u, 0, 0, 0}));
    const auto parts = static_cast<uint32_t>(out.size());
    out.resize(out.size() + size_t{kPart} * kParts + 4);
    const uint32_t header = parts + kPart * kParts;
    set_word(out, 4, header);
    set_word(out, header, kParts);
    set_word(out, parts + kPart + 8, chunk);
    std::memcpy(out.data() + parts + kPart + 20, geometry.data(),
                geometry.size() * sizeof(uint32_t));
    return out;
}

/** Adds the two triangles of four places that go around. The places are as on a screen, with y
 * down, and the model has them as the disc does. */
inline void add_face(std::vector<df::level::ModelTriangle> &out, const std::array<Place, 4> &c) {
    for (const auto &[a, b] : {std::pair{1, 2}, std::pair{2, 3}}) {
        df::level::ModelTriangle t;
        t.corners[0].place = c[0];
        t.corners[1].place = c[size_t(a)];
        t.corners[2].place = c[size_t(b)];
        for (auto &corner : t.corners) {
            corner.place = {-corner.place[0], -corner.place[1], corner.place[2]};
            corner.uv = {corner.place[0], corner.place[1]};
            corner.tint = {1, 1, 1};
        }
        out.push_back(t);
    }
}

/** A texture of one color with darker dots. */
inline sys::MenuImage dotted(int width, int height, uint32_t color, uint32_t dot) {
    sys::MenuImage out{width, height, {}};
    for (int i = 0; i < width * height; ++i) {
        const int x = i % width, y = i / width;
        out.texels.push_back(x % 8 < 2 && y % 8 < 2 ? dot : color);
    }
    return out;
}

/** The brick: a box whose front has a hollow with sloped walls. */
inline df::level::CursorModel made_brick() {
    constexpr float w = 0.094531f, l = 0.189844f, front = -0.0625f, back = 0.065625f;
    constexpr float open_w = 0.065625f, open_l = 0.165625f;
    constexpr float floor_w = 0.028906f, floor_l = 0.121875f, floor = -0.045313f;
    const auto ring = [](float x, float y, float z) {
        return std::array<Place, 4>{{{-x, -y, z}, {x, -y, z}, {x, y, z}, {-x, y, z}}};
    };
    const auto outer = ring(w, l, front), rear = ring(w, l, back);
    const auto mouth = ring(open_w, open_l, front), low = ring(floor_w, floor_l, floor);
    df::level::CursorModel out;
    add_face(out.triangles, low);
    add_face(out.triangles, rear);
    for (size_t i = 0; i < 4; ++i) {
        const size_t j = (i + 1) % 4;
        add_face(out.triangles, {outer[i], outer[j], mouth[j], mouth[i]});
        add_face(out.triangles, {mouth[i], mouth[j], low[j], low[i]});
        add_face(out.triangles, {outer[i], outer[j], rear[j], rear[i]});
    }
    out.textures = {dotted(129, 64, 0xff5a4678u, 0xff281e3cu),
                    dotted(129, 32, 0xff466ec8u, 0xff1e3250u)};
    return out;
}

/** The crystal: a point, five sides and a flat end. */
inline df::level::CursorModel made_shard() {
    constexpr float radius = 0.457f, tip = -0.9f, neck = -0.35f, end = 0.85f;
    const auto around = [](size_t i, float y) {
        const float turned = float(i % 5) * 2.0f * std::numbers::pi_v<float> / 5.0f;
        return Place{radius * std::cos(turned), y, radius * std::sin(turned)};
    };
    df::level::CursorModel out;
    for (size_t i = 0; i < 5; ++i) {
        const Place point{0, tip, 0};
        add_face(out.triangles, {point, around(i, neck), around(i + 1, neck), point});
        out.triangles.pop_back(); // The point has no second triangle.
        add_face(out.triangles,
                 {around(i, neck), around(i + 1, neck), around(i + 1, end), around(i, end)});
    }
    for (size_t i = 1; i < 4; ++i) {
        add_face(out.triangles,
                 {around(0, end), around(i, end), around(i + 1, end), around(0, end)});
        out.triangles.pop_back();
    }
    for (auto &t : out.triangles) {
        for (auto &corner : t.corners) {
            corner.tint = {0.75f, 0.6f, 1.0f};
        }
    }
    out.textures = {dotted(64, 64, 0xffebd7d2u, 0xffffffffu)};
    return out;
}
} // namespace dfs::test
