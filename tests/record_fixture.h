// SPDX-License-Identifier: GPL-3.0-or-later
/** Made up pads, props, demos, maps and icons in the layouts of the disc. */
#pragma once
#include <bit>
#include <cstdint>
#include <initializer_list>
#include <string_view>
#include <vector>

namespace dfs::test {

/** Adds numbers of this many bytes each. */
inline void add(std::vector<uint8_t> &out, std::initializer_list<uint32_t> values,
                size_t bytes = 4) {
    for (const uint32_t value : values) {
        for (size_t i = 0; i < bytes; ++i) {
            out.push_back(static_cast<uint8_t>(value >> (8 * i)));
        }
    }
}
inline void add_floats(std::vector<uint8_t> &out, std::initializer_list<float> values) {
    for (const float value : values) {
        add(out, {std::bit_cast<uint32_t>(value)});
    }
}
/** Adds a field of letters, and a byte that an older text left at its end. */
inline void add_field(std::vector<uint8_t> &out, std::string_view text, size_t size,
                      uint8_t left = 0) {
    for (size_t i = 0; i < size; ++i) {
        const auto letter = i < text.size() ? static_cast<uint8_t>(text[i]) : uint8_t{0};
        out.push_back(i + 1 == size ? left : letter);
    }
}

/** Two pads and the link between them. The first pad stands at this x. */
inline std::vector<uint8_t> pad_file(float x = 1.5f) {
    std::vector<uint8_t> out;
    add(out, {1, 2, 1});
    for (const uint32_t id : {1001u, 1002u}) {
        add(out, {id, 0x21});
        add(out, {3, 0xffff}, 2);
        add_floats(out, {id == 1001 ? x : 0.1f, -2.25f, 1e20f, 90.0f});
    }
    add(out, {3, 1001, 1002, 0, 0});
    return out;
}

/** One prop. */
inline std::vector<uint8_t> prop_file() {
    std::vector<uint8_t> out;
    add(out, {1, 1, 1001, 194});
    add_floats(out, {-10.5f, 0.0f, 3.3f, 270.0f});
    return out;
}

/** A demo of two frames. */
inline std::vector<uint8_t> demo_file() {
    std::vector<uint8_t> out;
    for (uint32_t byte = 0; byte < 112; ++byte) {
        out.push_back(static_cast<uint8_t>(byte * 5));
    }
    for (uint32_t byte = 0; byte < 26 * 2; ++byte) {
        out.push_back(static_cast<uint8_t>(byte * 7));
    }
    return out;
}

/** A map with two tiles, of which the first holds two items. */
inline std::vector<uint8_t> map_file() {
    std::vector<uint8_t> out;
    add(out, {0x1324626, 114, 0x1324627, 172, 0x3e, 2});
    add(out, {4, 11}, 2);
    add_field(out, "Duplex", 32, 0x55);
    add_field(out, "Caf\xe9 of two rooms", 128);
    add(out, {0x1324628, 36 * 2 + 4 * 2});
    for (const uint32_t items : {2u, 0u}) {
        add(out, {7, 0x01020304});
        add(out, {0x8001, items}, 2);
        add(out, {0xc8c8c8ff});
        add(out, {2, 9}, 1);
        add(out, {0xbeef}, 2);
        add(out, {12, 0xffffffff, 14, 3});
        for (uint32_t item = 0; item < items; ++item) {
            add(out, {0xfffe, 1003}, 2);
        }
    }
    add(out, {0x1324629, 292});
    return out;
}

/** An icon of one triangle. A packed picture is one run and some pixels, and a plain one is one
 *  color. */
inline std::vector<uint8_t> icon_file(bool packed = true) {
    std::vector<uint8_t> out;
    add(out, {0x10000, 1, packed ? 15u : 7u});
    add_floats(out, {1.0f});
    add(out, {3});
    for (uint32_t corner = 0; corner < 3; ++corner) {
        add(out, {corner, 0xf000, 2, 0x400}, 2);
        add(out, {0, 0x1000, 0, 0}, 2);
        add(out, {corner * 2048, 4096}, 2);
        add(out, {255, 128, corner, 128}, 1);
    }
    add(out, {1, 60});
    add_floats(out, {0.7f});
    add(out, {0, 1, 0, 2});
    add_floats(out, {0.0f, 1.0f, 30.0f, 1.0f});
    if (!packed) {
        for (uint32_t pixel = 0; pixel < 128 * 128; ++pixel) {
            add(out, {0x7fff}, 2);
        }
        return out;
    }
    add(out, {2 + 2 + 2 + 2 * 100});
    add(out, {128 * 128 - 100, 0x1234, 0x10000 - 100}, 2);
    for (uint32_t pixel = 0; pixel < 100; ++pixel) {
        add(out, {pixel}, 2);
    }
    return out;
}

} // namespace dfs::test
