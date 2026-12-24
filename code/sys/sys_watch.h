// SPDX-License-Identifier: GPL-3.0-or-later
// Memory that knows which of its blocks were written. The host memory manager does the watching, so
// a write through any pointer on any thread counts and no store has to report itself.
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace dfs::sys {
/** The bytes of one watched block. It is a multiple of every host page size this program meets. */
inline constexpr unsigned kWatchBlockShift = 16;
inline constexpr size_t kWatchBlockBytes = size_t{1} << kWatchBlockShift;

/**
 * A zeroed block of memory that can be watched. While it is watched, the first write to a block
 * costs one fault and later ones cost nothing. The system itself does not fault: a file read
 * straight into a watched block fails, so such a caller calls watch_touch first.
 */
class WatchedMemory {
  public:
    /** Reserves the bytes, a multiple of the block size. Throws when the host refuses. */
    explicit WatchedMemory(size_t bytes);
    /** Ends the watch and frees the bytes. */
    ~WatchedMemory();
    WatchedMemory(const WatchedMemory &) = delete;
    WatchedMemory &operator=(const WatchedMemory &) = delete;

    /** The first byte. */
    uint8_t *data() const {
        return base_;
    }
    /** The bytes. */
    std::span<uint8_t> bytes() const {
        return {base_, size_};
    }
    /** How many blocks the bytes have. */
    size_t blocks() const {
        return size_ / kWatchBlockBytes;
    }
    /** Starts or ends the watch. A start forgets every earlier write. */
    void watch(bool on);
    /** Tells whether the watch runs. */
    bool watching() const {
        return watching_.load(std::memory_order_acquire);
    }
    /** Lists the blocks written since the last call, in rising order, and watches them again. No
     *  other thread may write during the call. */
    void collect(std::vector<uint32_t> &written);
    /** Counts the blocks of a range as written and lets everyone write them, the system too. */
    void touch(std::span<const uint8_t> range);
    /** Opens the block of a faulting address. False when the address is not in a watched block.
     * Runs inside the fault handler. */
    bool open(const void *address) noexcept;

    /** Finds the watched memory an address belongs to, or null. */
    static WatchedMemory *find(const void *address) noexcept;

  private:
    /** Makes a run of blocks writable, or read only so that the next write is seen. */
    void allow(size_t first, size_t count, bool writes) const;

    uint8_t *base_ = nullptr;
    size_t size_;
    std::unique_ptr<std::atomic<uint8_t>[]> written_;
    std::atomic<bool> watching_{false};
};

/** Prepares a range for a write by the system, such as a file read. Does nothing for memory that is
 *  not watched. */
void watch_touch(std::span<const uint8_t> range);
} // namespace dfs::sys
