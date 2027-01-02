// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_mc_image.h"
#include "sys_public.h"
#include <algorithm>
#include <array>
#include <cstring>

namespace dfs::sys::mc {
namespace {
/** Bytes of the parity of a page, and where its padding starts. */
constexpr unsigned kEccBytes = 12;
constexpr unsigned kPadOffset = 524;
constexpr unsigned kPadBytes = 4;
constexpr uint8_t kErasedByte = 0xff;

/** Error correction code geometry, in bytes. */
constexpr unsigned kEccQuarterBytes = 128;
constexpr unsigned kEccParityBit = 128;
constexpr unsigned kEccColumnMask = 0x77, kEccLineMask = 127;
/** Bytes of parity that cover one quarter of a page. */
constexpr unsigned kEccGroupBytes = 3;

/** The values of one byte, and the bits of a column code. */
constexpr unsigned kByteValues = 256, kByteBits = 8;
constexpr unsigned kColumnParityBit = 0x80, kColumnAddressShift = 4, kLastColumn = 7;

// Each set bit contributes its column address and its complement. Odd byte
// parity contributes the same pair for the row within the 128-byte quarter.
constexpr auto columns = [] {
    std::array<uint8_t, kByteValues> codes{};
    for (unsigned i = 0; i < kByteValues; ++i) {
        for (unsigned bit = 0; bit < kByteBits; ++bit) {
            if (i & (1u << bit)) {
                codes[i] ^= static_cast<uint8_t>(kColumnParityBit | (bit << kColumnAddressShift) |
                                                 (kLastColumn - bit));
            }
        }
    }
    return codes;
}();

/** Computes the error correction code of the data bytes of a page. */
std::array<uint8_t, kEccBytes> ecc(const uint8_t *data) {
    std::array<uint8_t, kEccBytes> result{};
    for (unsigned q = 0; q < kEccBytes; q += kEccGroupBytes) {
        unsigned col = 0, low = 0, high = 0;
        for (unsigned i = 0; i < kEccQuarterBytes; ++i) {
            auto code = columns[*data++];
            col ^= code;
            if (code & kEccParityBit) {
                low ^= ~i;
                high ^= i;
            }
        }
        result[q] = static_cast<uint8_t>(~col & kEccColumnMask);
        result[q + 1] = static_cast<uint8_t>(~low & kEccLineMask);
        result[q + 2] = static_cast<uint8_t>(~high & kEccLineMask);
    }
    return result;
}
/** Tells whether every byte of a span is erased flash. */
bool erased(const uint8_t *p, size_t size) {
    return std::all_of(p, p + size, [](uint8_t b) { return b == kErasedByte; });
}
} // namespace

const uint8_t *Image::page(unsigned n) const {
    return reinterpret_cast<const uint8_t *>(bytes.data()) + static_cast<size_t>(n) * stride;
}
uint8_t *Image::edit(unsigned n) {
    dirty.set(n);
    return reinterpret_cast<uint8_t *>(bytes.data()) + static_cast<size_t>(n) * stride;
}

bool Image::check_ecc(bool &blank) const {
    for (unsigned i = 0; i < kPageCount; ++i) {
        auto p = page(i);
        if (erased(p, kRawPageBytes)) {
            continue;
        }
        blank = blank && erased(p, kPageDataBytes);
        auto code = ecc(p);
        if (!std::equal(code.begin(), code.end(), p + kPageDataBytes)) {
            return false;
        }
    }
    return true;
}

Image::Loaded Image::load(std::filesystem::path path) {
    location = std::move(path);
    const auto found = dfs::sys::read_file(location, bytes);
    if (found == dfs::sys::Read::missing) {
        return Loaded::missing;
    }
    const uintmax_t size = bytes.size();
    const bool sized = size == uintmax_t{kPageCount} * kRawPageBytes ||
                       size == uintmax_t{kPageCount} * kPageDataBytes;
    if (found != dfs::sys::Read::ok || !sized) {
        return Loaded::refused;
    }
    stride = static_cast<unsigned>(size / kPageCount);
    if (erased(page(0), bytes.size())) {
        return Loaded::blank;
    }
    if (stride == kRawPageBytes) {
        bool blank = true;
        if (!check_ecc(blank)) {
            return Loaded::refused;
        }
        if (blank) {
            return Loaded::blank;
        }
    }
    return Loaded::used;
}

void Image::erase() {
    bytes.assign(static_cast<size_t>(kPageCount) * stride, '\xff');
    dirty.set();
}

void Image::seal() {
    for (unsigned i = 0; i < kPageCount; ++i) {
        if (dirty[i]) {
            auto p = edit(i);
            auto code = ecc(p);
            std::copy(code.begin(), code.end(), p + kPageDataBytes);
            std::memset(p + kPadOffset, 0, kPadBytes);
        }
    }
}

bool Image::store(bool sealed) {
    if (dirty.none()) {
        return true;
    }
    if (sealed && stride == kRawPageBytes) {
        seal();
    }
    const bool written = dfs::sys::write_atomic(location, bytes);
    dirty.reset();
    return written;
}
} // namespace dfs::sys::mc
