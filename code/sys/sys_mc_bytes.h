// SPDX-License-Identifier: GPL-3.0-or-later
// The little endian numbers on the pages of a memory card.
#pragma once
#include <cstdint>

namespace dfs::sys::mc {
/** Bytes of a 32 bit value, and the value of a byte of erased flash. */
inline constexpr unsigned kWordBytes = 4;
inline constexpr uint8_t kErasedByte = 0xff;

/** Reads a little endian 16 bit value. */
inline unsigned half(const uint8_t *p) {
    constexpr unsigned kByteBits = 8;
    return p[0] | (static_cast<unsigned>(p[1]) << kByteBits);
}
/** Reads a little endian 32 bit value. */
inline unsigned word(const uint8_t *p) {
    constexpr unsigned kHalfBits = 16;
    return half(p) | (half(p + 2) << kHalfBits);
}
/** Writes a little endian 16 bit value. */
inline void put16(uint8_t *p, unsigned x) {
    constexpr unsigned kByteBits = 8;
    p[0] = static_cast<uint8_t>(x);
    p[1] = static_cast<uint8_t>(x >> kByteBits);
}
/** Writes a little endian 32 bit value. */
inline void put(uint8_t *p, unsigned x) {
    constexpr unsigned kHalfBits = 16;
    put16(p, x);
    put16(p + 2, x >> kHalfBits);
}
} // namespace dfs::sys::mc
