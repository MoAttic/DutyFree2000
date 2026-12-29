// SPDX-License-Identifier: GPL-3.0-or-later
// Little endian numbers in the files of the disc and the pack.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace df::level {

/** The bits of a byte. */
inline constexpr uint32_t kBitsOfByte = 8;

/** Appends the lowest bytes of a number, the lowest first. */
inline void append(std::vector<uint8_t> &out, uint32_t value, size_t bytes = sizeof(uint32_t)) {
    for (size_t i = 0; i < bytes; ++i) {
        out.push_back(static_cast<uint8_t>(value >> (i * kBitsOfByte)));
    }
}

/** Appends a run of bytes to the end of a file that is being built. It grows the file and then
 *  copies, since GCC takes an insert after a push_back for a write in front of the buffer. */
inline void append(std::vector<uint8_t> &out, std::span<const uint8_t> bytes) {
    const size_t start = out.size();
    out.resize(start + bytes.size());
    std::ranges::copy(bytes, std::span(out).subspan(start).begin());
}

/** Appends the letters of a tag. */
inline void append(std::vector<uint8_t> &out, std::string_view letters) {
    const size_t start = out.size();
    out.resize(start + letters.size());
    std::ranges::copy(letters, std::span(out).subspan(start).begin());
}

/** Takes the next bytes off the front. Throws std::runtime_error when too few are left. */
inline std::span<const uint8_t> take_bytes(std::span<const uint8_t> &rest, size_t count) {
    if (count > rest.size()) {
        throw std::runtime_error("The file ends early");
    }
    const auto taken = rest.first(count);
    rest = rest.subspan(count);
    return taken;
}

/** Takes a number off the front, its lowest byte first. */
inline uint32_t take_number(std::span<const uint8_t> &rest, size_t bytes = sizeof(uint32_t)) {
    const auto from = take_bytes(rest, bytes);
    uint32_t value = 0;
    for (size_t i = 0; i < bytes; ++i) {
        value |= uint32_t{from[i]} << (i * kBitsOfByte);
    }
    return value;
}

} // namespace df::level
