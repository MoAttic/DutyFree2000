// SPDX-License-Identifier: GPL-3.0-or-later
// Write watching over the host memory manager. POSIX hosts protect the blocks and open one at its
// first write from the fault handler. Windows keeps the list of written pages itself.
#include "sys_watch.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <stdexcept>
#ifdef _WIN32
#include <windows.h>
#else
#include <csignal>
#include <mutex>
#include <sys/mman.h>
#endif

namespace dfs::sys {
namespace {
/** How many watched memories can live at once. The guest has three. */
constexpr size_t kMaxMemories = 16;
/** Every living memory. The fault handler reads the table, so it is lock free and never grows. */
std::array<std::atomic<WatchedMemory *>, kMaxMemories> g_memories{};

/** Puts a memory into the table. */
void enlist(WatchedMemory *memory) {
    for (auto &slot : g_memories) {
        WatchedMemory *empty = nullptr;
        if (slot.compare_exchange_strong(empty, memory)) {
            return;
        }
    }
    throw std::runtime_error("Too many watched memories");
}

/** Takes a memory out of the table. */
void discharge(const WatchedMemory *memory) {
    for (auto &slot : g_memories) {
        if (slot.load() == memory) {
            slot.store(nullptr);
        }
    }
}

#ifndef _WIN32
/** What handled the signal before this file did. */
struct sigaction g_previous{};

/** Hands a fault that is not ours to the handler that was there before, such as the crash report.
 */
void forward_fault(int number, siginfo_t *info, void *context) {
    if ((g_previous.sa_flags & SA_SIGINFO) != 0) {
        g_previous.sa_sigaction(number, info, context);
        return;
    }
    if (g_previous.sa_handler != SIG_DFL && g_previous.sa_handler != SIG_IGN) {
        g_previous.sa_handler(number);
        return;
    }
    // The access runs again on return and then ends the process as it would have without us.
    sigaction(number, &g_previous, nullptr);
}

/** Opens the block that a write hit. */
void on_fault(int number, siginfo_t *info, void *context) {
    const int kept = errno;
    WatchedMemory *memory = WatchedMemory::find(info->si_addr);
    if (memory == nullptr || !memory->open(info->si_addr)) {
        forward_fault(number, info, context);
    }
    errno = kept;
}

/** Installs the fault handler once, over the one that stands there. */
void install_handler() {
    static std::once_flag once;
    std::call_once(once, [] {
        struct sigaction ours{};
        ours.sa_sigaction = on_fault;
        ours.sa_flags = SA_SIGINFO | SA_ONSTACK;
        sigemptyset(&ours.sa_mask);
        if (sigaction(SIGSEGV, &ours, &g_previous) != 0) {
            throw std::runtime_error("Cannot watch memory");
        }
    });
}
#endif
} // namespace

WatchedMemory::WatchedMemory(size_t bytes)
    : size_(bytes), written_(std::make_unique<std::atomic<uint8_t>[]>(bytes / kWatchBlockBytes)) {
    if (bytes == 0 || bytes % kWatchBlockBytes != 0) {
        throw std::invalid_argument("Watched memory is not whole blocks");
    }
#ifdef _WIN32
    base_ = static_cast<uint8_t *>(
        VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_READWRITE));
    if (base_ == nullptr) {
        throw std::runtime_error("Cannot reserve watched memory");
    }
#else
    // The spare block aligns the start, and what is left of it behind the end stays closed.
    const size_t reserved = bytes + 2 * kWatchBlockBytes;
    void *raw = mmap(nullptr, reserved, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (raw == MAP_FAILED) {
        throw std::runtime_error("Cannot reserve watched memory");
    }
    const auto start = reinterpret_cast<uintptr_t>(raw);
    const uintptr_t aligned = (start + kWatchBlockBytes - 1) / kWatchBlockBytes * kWatchBlockBytes;
    base_ = static_cast<uint8_t *>(raw) + (aligned - start);
    if (aligned != start) {
        munmap(raw, aligned - start);
    }
    const uintptr_t keep = aligned + bytes + kWatchBlockBytes;
    if (keep < start + reserved) {
        munmap(base_ + bytes + kWatchBlockBytes, start + reserved - keep);
    }
    allow(0, blocks(), true);
#endif
    enlist(this);
}

WatchedMemory::~WatchedMemory() {
    discharge(this);
#ifdef _WIN32
    VirtualFree(base_, 0, MEM_RELEASE);
#else
    munmap(base_, size_ + kWatchBlockBytes);
#endif
}

void WatchedMemory::allow([[maybe_unused]] size_t first, [[maybe_unused]] size_t count,
                          [[maybe_unused]] bool writes) const {
#ifndef _WIN32
    if (mprotect(base_ + first * kWatchBlockBytes, count * kWatchBlockBytes,
                 writes ? PROT_READ | PROT_WRITE : PROT_READ) != 0) {
        throw std::runtime_error("Cannot protect watched memory");
    }
#endif
}

void WatchedMemory::watch(bool on) {
    for (size_t i = 0; i < blocks(); ++i) {
        written_[i].store(0, std::memory_order_relaxed);
    }
#ifdef _WIN32
    if (on && ResetWriteWatch(base_, size_) != 0) {
        throw std::runtime_error("Cannot watch memory");
    }
    watching_.store(on, std::memory_order_release);
#else
    if (on) {
        install_handler();
        watching_.store(true, std::memory_order_release);
        allow(0, blocks(), false);
    } else {
        allow(0, blocks(), true);
        watching_.store(false, std::memory_order_release);
    }
#endif
}

void WatchedMemory::collect(std::vector<uint32_t> &written) {
    written.clear();
#ifdef _WIN32
    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    std::vector<void *> pages(size_ / system.dwPageSize);
    ULONG_PTR count = pages.size();
    DWORD granularity = 0;
    if (GetWriteWatch(WRITE_WATCH_FLAG_RESET, base_, size_, pages.data(), &count, &granularity) !=
        0) {
        throw std::runtime_error("Cannot read the watched pages");
    }
    for (ULONG_PTR i = 0; i < count; ++i) {
        const auto offset = static_cast<size_t>(static_cast<uint8_t *>(pages[i]) - base_);
        written_[offset / kWatchBlockBytes].store(1, std::memory_order_relaxed);
    }
#endif
    for (size_t i = 0; i < blocks(); ++i) {
        if (written_[i].exchange(0, std::memory_order_acq_rel) != 0) {
            written.push_back(static_cast<uint32_t>(i));
        }
    }
    // Neighbors close together, since each call into the system costs far more than a longer run.
    for (size_t from = 0; from < written.size();) {
        size_t to = from + 1;
        while (to < written.size() && written[to] == written[to - 1] + 1) {
            ++to;
        }
        allow(written[from], to - from, false);
        from = to;
    }
}

void WatchedMemory::touch(std::span<const uint8_t> range) {
    if (range.empty() || !watching()) {
        return;
    }
    const auto offset = static_cast<size_t>(range.data() - base_);
    const size_t first = offset / kWatchBlockBytes;
    const size_t last = std::min(offset + range.size() - 1, size_ - 1) / kWatchBlockBytes;
    for (size_t i = first; i <= last; ++i) {
        written_[i].store(1, std::memory_order_release);
    }
    allow(first, last - first + 1, true);
}

bool WatchedMemory::open(const void *address) noexcept {
    if (!watching()) {
        return false;
    }
#ifdef _WIN32
    (void)address;
    return false; // Windows never faults on a watched page
#else
    const auto offset = static_cast<size_t>(static_cast<const uint8_t *>(address) - base_);
    const size_t block = offset / kWatchBlockBytes;
    written_[block].store(1, std::memory_order_release);
    return mprotect(base_ + block * kWatchBlockBytes, kWatchBlockBytes, PROT_READ | PROT_WRITE) ==
           0;
#endif
}

WatchedMemory *WatchedMemory::find(const void *address) noexcept {
    const auto at = reinterpret_cast<uintptr_t>(address);
    for (auto &slot : g_memories) {
        WatchedMemory *memory = slot.load(std::memory_order_acquire);
        if (memory == nullptr) {
            continue;
        }
        const auto start = reinterpret_cast<uintptr_t>(memory->base_);
        if (at >= start && at < start + memory->size_) {
            return memory;
        }
    }
    return nullptr;
}

void watch_touch(std::span<const uint8_t> range) {
    if (WatchedMemory *memory = WatchedMemory::find(range.data())) {
        memory->touch(range);
    }
}
} // namespace dfs::sys
