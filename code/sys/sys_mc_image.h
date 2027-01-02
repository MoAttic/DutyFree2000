// SPDX-License-Identifier: GPL-3.0-or-later
// The raw pages of a PS2 memory card image: the bytes, their error correction code and the file
// they live in. It knows nothing of the file system on the pages.
#pragma once
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

namespace dfs::sys::mc {
/** Pages on a card image. */
inline constexpr unsigned kPageCount = 16384;
/** Data bytes of a page. */
inline constexpr unsigned kPageDataBytes = 512;
/** Bytes of a page that carries the error correction code and padding after the data. */
inline constexpr unsigned kRawPageBytes = 528;

/** The image of a card held in memory, which writes itself back whole. */
class Image {
  public:
    /** What a load found: no file, a file that is no card or fails its parity, a card without any
     *  data, or a card with data on it. */
    enum class Loaded { missing, refused, blank, used };

    /** Starts without a file and without pages. */
    Image() noexcept = default;
    /** Reads the image at a path, which stays the place that store writes to. */
    Loaded load(std::filesystem::path path);
    /** Fills every page with erased flash. */
    void erase();
    /** Writes the image back when a page changed, and computes the parity of the changed pages when
     *  sealed is true. False when the host refuses the write; the changes then count as dropped. */
    bool store(bool sealed);
    /** Returns a read only view of a page. */
    const uint8_t *page(unsigned n) const;
    /** Returns a writable view of a page and marks it dirty. */
    uint8_t *edit(unsigned n);

  private:
    std::filesystem::path location;
    std::string bytes;
    unsigned stride = kRawPageBytes;
    std::bitset<kPageCount> dirty;

    /** Checks the parity of every page and tells whether all pages are blank. */
    bool check_ecc(bool &blank) const;
    /** Writes the parity and the padding of every changed page. */
    void seal();
};
} // namespace dfs::sys::mc
