// SPDX-License-Identifier: GPL-3.0-or-later
// A large buffer for the tests that save a whole guest, some fifty megabytes at a time.
#pragma once
#include <cassert>
#include <cstddef>
#include <cstdint>
#if defined(__linux__)
#include <sys/mman.h>
#endif

namespace dfs::test {
/** Zeroed bytes. Linux maps all pages in the one call, which costs far less CPU than a fault on
 * every page of the several states a case holds. */
class MappedBytes {
  public:
    explicit MappedBytes(size_t size) : size_(size) {
#if defined(__linux__)
        void *pages = mmap(nullptr, size_, PROT_READ | PROT_WRITE,
                           MAP_PRIVATE | MAP_ANONYMOUS | MAP_POPULATE, -1, 0);
        assert(pages != MAP_FAILED);
        data_ = static_cast<uint8_t *>(pages);
#else
        data_ = new uint8_t[size_]();
#endif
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

  private:
    uint8_t *data_ = nullptr;
    size_t size_;
};
} // namespace dfs::test
