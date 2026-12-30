// SPDX-License-Identifier: GPL-3.0-or-later
// A large buffer for the tests that save a whole guest, some fifty megabytes at a time.
#pragma once
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#if defined(__linux__)
#include <sys/mman.h>
#endif

namespace dfs::test {
/** Bytes that all start as one value. Linux maps all pages in the one call, which costs far less
 * CPU than a fault on every page. Pages of zeros take no memory until someone writes them. */
class MappedBytes {
  public:
    explicit MappedBytes(size_t size, uint8_t fill = 0) : size_(size) {
#if defined(__linux__)
        const int written = fill != 0 ? MAP_POPULATE : 0;
        void *pages = mmap(nullptr, size_, PROT_READ | PROT_WRITE,
                           MAP_PRIVATE | MAP_ANONYMOUS | written, -1, 0);
        assert(pages != MAP_FAILED);
        data_ = static_cast<uint8_t *>(pages);
        if (fill == 0) {
            // A kernel that cannot do it maps them on use.
            (void)madvise(data_, size_, MADV_POPULATE_READ);
        }
#else
        data_ = new uint8_t[size_]();
#endif
        if (fill != 0) {
            std::memset(data_, fill, size_);
        }
    }
    MappedBytes(const MappedBytes &) = delete;
    MappedBytes &operator=(const MappedBytes &) = delete;
    ~MappedBytes() {
#if defined(__linux__)
        munmap(data_, size_);
#else
        delete[] data_;
#endif
    }
    uint8_t *data() const {
        return data_;
    }
    size_t size() const {
        return size_;
    }
    /** Makes every byte zero again. Linux drops the written pages, which costs far less CPU than
     * writing over all of a large buffer. */
    void clear() {
#if defined(__linux__)
        if (madvise(data_, size_, MADV_DONTNEED) != 0) {
            std::abort();
        }
#else
        std::memset(data_, 0, size_);
#endif
    }

  private:
    uint8_t *data_ = nullptr;
    size_t size_;
};
} // namespace dfs::test
