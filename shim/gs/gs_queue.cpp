// SPDX-License-Identifier: GPL-3.0-or-later
// The GS raster queue: one producer, one raster thread, a bounded ring of one field of data.
#include "gs/gs_queue.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace dfs::gs {
namespace {
// One field of GIF data at the busiest scenes of the game, in bytes. The producer blocks above it.
constexpr size_t kRingBytes = 4u << 20;
// Spare payload buffers kept for reuse so a steady stream allocates nothing.
constexpr size_t kSpareBuffers = 256;

enum class Kind : uint8_t { Gif, Priv, Present, Barrier };

struct Item {
    Kind kind = Kind::Gif;
    int path = 0;
    uint32_t offset = 0;
    uint64_t value = 0;
    std::vector<uint8_t> data;
};

struct Queue {
    std::mutex lock;
    std::condition_variable wake_raster, wake_producer;
    std::vector<Item> pending, spare;
    size_t in_flight_bytes = 0;
    uint64_t pushed = 0, done = 0;
    bool running = false, stopping = false;
    std::thread *raster = nullptr;
    Sink sink{};
    std::atomic<uint32_t> interrupts{0};
    std::atomic<uint64_t> busy_ns{0};
    std::atomic<uint64_t> kind_ns[4]{}, kind_items[4]{}, kind_max_ns[4]{}, blocked_ns{0},
        blocked_count{0}, gif_bytes{0};
    std::mutex frame_lock;
    std::vector<uint32_t> frame;
    int frame_w = 0, frame_h = 0;
    bool frame_fresh = false;
};

// Never destroyed, so a thread that is still blocked at process exit finds its state intact.
Queue &queue() {
    static Queue *q = new Queue();
    return *q;
}

[[noreturn]] void fatal(const char *message) {
    std::fprintf(stderr, "gs queue: %s\n", message);
    std::abort();
}

uint64_t now_ns() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                     std::chrono::steady_clock::now().time_since_epoch())
                                     .count());
}

void run_item(const Sink &sink, const Item &item) {
    switch (item.kind) {
    case Kind::Gif:
        sink.gif(item.data.data(), static_cast<uint32_t>(item.data.size() / 16), item.path);
        break;
    case Kind::Priv:
        sink.priv(item.offset, item.value);
        break;
    case Kind::Present:
        sink.present(item.value);
        break;
    case Kind::Barrier:
        break;
    }
}

void raster_main() {
    Queue &q = queue();
    std::vector<Item> work;
    for (;;) {
        {
            std::unique_lock<std::mutex> guard(q.lock);
            q.wake_raster.wait(guard, [&] { return !q.pending.empty() || q.stopping; });
            if (q.pending.empty())
                return;
            work.swap(q.pending);
        }
        const uint64_t start = now_ns();
        size_t bytes = 0;
        for (const Item &item : work) {
            const uint64_t began = now_ns();
            run_item(q.sink, item);
            const uint64_t took = now_ns() - began;
            const size_t k = static_cast<size_t>(item.kind);
            q.kind_ns[k].fetch_add(took, std::memory_order_relaxed);
            q.kind_items[k].fetch_add(1, std::memory_order_relaxed);
            if (took > q.kind_max_ns[k].load(std::memory_order_relaxed))
                q.kind_max_ns[k].store(took, std::memory_order_relaxed);
            bytes += item.data.size();
        }
        q.gif_bytes.fetch_add(bytes, std::memory_order_relaxed);
        q.busy_ns.fetch_add(now_ns() - start, std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> guard(q.lock);
            q.done += work.size();
            q.in_flight_bytes -= bytes;
            for (Item &item : work)
                if (q.spare.size() < kSpareBuffers && item.data.capacity())
                    q.spare.push_back(std::move(item));
        }
        work.clear();
        q.wake_producer.notify_all();
    }
}

// Appends one item, waiting while the ring is full. A single item larger than the ring is taken
// when the ring is empty, so it can never wait forever.
uint64_t enqueue(Kind kind, int path, uint32_t offset, uint64_t value,
                 std::span<const uint8_t> payload) {
    Queue &q = queue();
    std::unique_lock<std::mutex> guard(q.lock);
    if (!q.running)
        fatal("a push before start");
    auto room = [&] {
        return q.in_flight_bytes == 0 || q.in_flight_bytes + payload.size() <= kRingBytes;
    };
    if (!room()) {
        const uint64_t waited_from = now_ns();
        q.wake_producer.wait(guard, room);
        q.blocked_ns.fetch_add(now_ns() - waited_from, std::memory_order_relaxed);
        q.blocked_count.fetch_add(1, std::memory_order_relaxed);
    }
    Item item;
    if (!q.spare.empty()) {
        item = std::move(q.spare.back());
        q.spare.pop_back();
    }
    item.kind = kind;
    item.path = path;
    item.offset = offset;
    item.value = value;
    item.data.assign(payload.begin(), payload.end());
    q.in_flight_bytes += payload.size();
    q.pending.push_back(std::move(item));
    const uint64_t sequence = ++q.pushed;
    q.wake_raster.notify_one();
    return sequence;
}
} // namespace

void set_sink(const Sink &sink) {
    Queue &q = queue();
    std::lock_guard<std::mutex> guard(q.lock);
    if (q.running)
        fatal("set_sink while the raster thread runs");
    if (!sink.gif || !sink.priv || !sink.present)
        fatal("set_sink with a missing member");
    q.sink = sink;
}

void start() {
    Queue &q = queue();
    std::lock_guard<std::mutex> guard(q.lock);
    if (q.running)
        fatal("start while the raster thread runs");
    if (!q.sink.gif)
        fatal("start before set_sink");
    q.stopping = false;
    q.pushed = q.done = 0;
    q.in_flight_bytes = 0;
    q.running = true;
    q.raster = new std::thread(raster_main);
}

bool running() {
    Queue &q = queue();
    std::lock_guard<std::mutex> guard(q.lock);
    return q.running;
}

void drain() {
    Queue &q = queue();
    const uint64_t sequence = enqueue(Kind::Barrier, 0, 0, 0, {});
    std::unique_lock<std::mutex> guard(q.lock);
    q.wake_producer.wait(guard, [&] { return q.done >= sequence; });
}

void stop() {
    Queue &q = queue();
    drain();
    {
        std::lock_guard<std::mutex> guard(q.lock);
        q.stopping = true;
    }
    q.wake_raster.notify_all();
    q.raster->join();
    delete q.raster;
    std::lock_guard<std::mutex> guard(q.lock);
    q.raster = nullptr;
    q.running = false;
}

void push_gif(std::span<const uint8_t> quadwords, int path) {
    if (quadwords.size() % 16)
        fatal("a GIF push that is not whole quadwords");
    enqueue(Kind::Gif, path, 0, 0, quadwords);
}

void push_priv(uint32_t offset, uint64_t value) {
    enqueue(Kind::Priv, 0, offset, value, {});
}

void push_present(uint64_t field) {
    enqueue(Kind::Present, 0, 0, field, {});
}

uint32_t take_interrupts() {
    Queue &q = queue();
    if (!q.interrupts.load(std::memory_order_relaxed))
        return 0;
    return q.interrupts.exchange(0, std::memory_order_acq_rel);
}

void raise_interrupts(uint32_t csr_bits) {
    queue().interrupts.fetch_or(csr_bits, std::memory_order_acq_rel);
}

void write_stats(std::FILE *out) {
    Queue &q = queue();
    static const char *const names[4] = {"gif", "priv", "present", "barrier"};
    std::fprintf(out, "gs raster: gif bytes %llu, producer waited %llu ms in %llu stalls\n",
                 static_cast<unsigned long long>(q.gif_bytes.load()),
                 static_cast<unsigned long long>(q.blocked_ns.load() / 1000000),
                 static_cast<unsigned long long>(q.blocked_count.load()));
    for (size_t k = 0; k < 3; ++k)
        std::fprintf(out, "gs raster: %s items %llu total %llu ms max %llu ms\n", names[k],
                     static_cast<unsigned long long>(q.kind_items[k].load()),
                     static_cast<unsigned long long>(q.kind_ns[k].load() / 1000000),
                     static_cast<unsigned long long>(q.kind_max_ns[k].load() / 1000000));
}

uint64_t take_busy_ns() {
    return queue().busy_ns.exchange(0, std::memory_order_relaxed);
}

void publish_frame(std::span<const uint32_t> pixels, int width, int height) {
    Queue &q = queue();
    std::lock_guard<std::mutex> guard(q.frame_lock);
    q.frame.assign(pixels.begin(), pixels.end());
    q.frame_w = width;
    q.frame_h = height;
    q.frame_fresh = true;
}

bool take_frame(const std::function<void(std::span<const uint32_t>, int, int)> &sink) {
    Queue &q = queue();
    std::vector<uint32_t> local;
    int width = 0, height = 0;
    {
        std::lock_guard<std::mutex> guard(q.frame_lock);
        if (!q.frame_fresh)
            return false;
        local.swap(q.frame);
        width = q.frame_w;
        height = q.frame_h;
        q.frame_fresh = false;
    }
    sink(local, width, height);
    std::lock_guard<std::mutex> guard(q.frame_lock);
    if (q.frame.empty())
        q.frame.swap(local);
    return true;
}
} // namespace dfs::gs
