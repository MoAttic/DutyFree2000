// SPDX-License-Identifier: GPL-3.0-or-later
// Exact comparisons of whole guests without a second buffer of forty six megabytes for each.
#pragma once
#include "client/snd_public.h"
#include "ee/guest_state.h"
#include "gs/gs_state.h"
#include "mapped_bytes.h"
#include "shim.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>
#if defined(__linux__)
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace dfs::test {
/** The memories of the guest in the order a save holds them behind its tables. */
inline std::array<std::span<uint8_t>, 3> guest_memories() {
    return {{{g_ram, PS2_RAM_SIZE},
             {reinterpret_cast<uint8_t *>(gs_vram), kGsVramWords * sizeof(uint32_t)},
             sound_spu_memory()}};
}

/** Maps the pages the guest never wrote, which read as zeros, in one call for each memory. Else the
 * first save or digest faults on each of them. */
inline void map_guest_memories() {
#if defined(__linux__)
    for (const auto memory : guest_memories()) {
        // A kernel that cannot do it maps them on use.
        (void)madvise(memory.data(), memory.size(), MADV_POPULATE_READ);
    }
#endif
}

/** Every byte of a guest as a save holds it: its tables and then its memories. */
using GuestImage = std::array<std::span<const uint8_t>, 4>;

/** The image a full save holds. */
inline GuestImage image_of(std::span<const uint8_t> saved) {
    assert(saved.size() == kGuestStateBytes);
    GuestImage image{saved.first(kGuestTableBytes)};
    size_t at = kGuestTableBytes;
    const auto memories = guest_memories();
    for (size_t i = 0; i < memories.size(); ++i) {
        image[i + 1] = saved.subspan(at, memories[i].size());
        at += memories[i].size();
    }
    assert(at == saved.size());
    return image;
}

/** Tells whether two images have the same bytes. */
inline bool same_image(const GuestImage &a, const GuestImage &b) {
    return std::equal(a.begin(), a.end(), b.begin(), [](const auto &x, const auto &y) {
        return x.size() == y.size() && std::memcmp(x.data(), y.data(), x.size()) == 0;
    });
}

/**
 * Takes a save like a full buffer and keeps the tables of it alone. On Linux the memories land in
 * one small window over and over, so they cost no pages. It serves as the slot of a ring that is
 * never loaded, and for the tables of the guest as it is now.
 */
class TableRoom {
  public:
    TableRoom() {
#if defined(__linux__)
        constexpr size_t kWindow = size_t{2} << guest::kMebibyteShift;
        static_assert(kGuestMemoryBytes % kWindow == 0);
        void *whole =
            mmap(nullptr, kGuestStateBytes, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        assert(whole != MAP_FAILED);
        bytes_ = static_cast<uint8_t *>(whole);
        const int window = memfd_create("window", MFD_CLOEXEC);
        assert(window >= 0 && ftruncate(window, off_t{kWindow}) == 0);
        lay(0, kGuestTableBytes, MAP_PRIVATE | MAP_ANONYMOUS, -1); // its zeros take no pages
        for (size_t at = kGuestTableBytes; at < kGuestStateBytes; at += kWindow) {
            lay(at, kWindow, MAP_SHARED | MAP_POPULATE, window);
        }
        close(window);
#endif
    }
    TableRoom(const TableRoom &) = delete;
    TableRoom &operator=(const TableRoom &) = delete;
    ~TableRoom() {
#if defined(__linux__)
        munmap(bytes_, kGuestStateBytes);
#endif
    }
    uint8_t *begin() {
        return bytes_;
    }
    uint8_t *end() {
        return bytes_ + kGuestStateBytes;
    }
    /** The image of the guest as it is now. It holds until the guest or this room changes. */
    GuestImage now() {
        const auto saved = guest_save(*this);
        assert(saved == guest::StateResult::Ok);
        GuestImage image{std::span<const uint8_t>(bytes_, kGuestTableBytes)};
        const auto memories = guest_memories();
        std::copy(memories.begin(), memories.end(), image.begin() + 1);
        return image;
    }

  private:
#if defined(__linux__)
    /** Lays pages over a part of the room. */
    void lay(size_t at, size_t size, int kind, int file) {
        void *const laid =
            mmap(bytes_ + at, size, PROT_READ | PROT_WRITE, kind | MAP_FIXED, file, 0);
        assert(laid == bytes_ + at);
    }
    uint8_t *bytes_ = nullptr;
#else
    std::vector<uint8_t> whole_ = std::vector<uint8_t>(kGuestStateBytes);
    uint8_t *bytes_ = whole_.data();
#endif
};
} // namespace dfs::test
