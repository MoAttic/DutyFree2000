// SPDX-License-Identifier: GPL-3.0-or-later
// The GS raster queue: one producer, one raster thread, a bounded ring of one field of data.
#include "gs/gs_queue.h"
#include "gs/gs_queue_host.h"
#include "sys/sys_report.h"
#include "sys/sys_time.h"
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <utility>
#include <vector>

namespace dfs::gs {
namespace {
// One field of GIF data at the busiest scenes of the game, in bytes. The producer blocks above it.
constexpr size_t kRingBytes = 4u << 20;
// Spare payload buffers kept for reuse so a steady stream allocates nothing.
constexpr size_t kSpareBuffers = 256;

// The bytes of one quadword, the unit of a GIF packet.
constexpr size_t kQuadwordBytes = 16;
// How many kinds of queue item there are, for the per kind counters.
constexpr size_t kKindCount = 4;
// The kinds the stats report. The barrier kind does no work, so it is left out.
constexpr size_t kReportedKinds = kKindCount - 1;

/** The kinds of work the guest thread hands to the raster thread. */
enum class Kind : uint8_t { Gif, Priv, Present, Barrier };

/** One queued unit of work: a GIF packet, a privileged write, a present marker or a barrier. */
struct Item {
    Kind kind = Kind::Gif;
    int path = 0;
    uint32_t offset = 0;
    uint64_t value = 0;
    std::vector<uint8_t> data;
};

/** The shared state of the queue: the pending items, the raster thread and the counters. */
struct Queue {
    std::mutex lock;
    std::condition_variable wake_raster, wake_producer;
    std::vector<Item> pending, spare;
    std::vector<Item> work; /**< The items the raster thread runs. It alone touches them. */
    size_t in_flight_bytes = 0;
    uint64_t pushed = 0, done = 0;
    bool running = false, stopping = false;
    Sink sink{};
    std::atomic<uint32_t> interrupts{0};
    std::atomic<uint64_t> busy_ns{0};
    std::atomic<uint64_t> kind_ns[kKindCount]{}, kind_items[kKindCount]{},
        kind_max_ns[kKindCount]{}, gif_bytes{0};
    std::atomic<uint64_t> ring_ns{0}, ring_count{0}, drain_ns{0}, drain_count{0};
    std::mutex frame_lock;
    sys::GpuDisplay frame;
    int frame_w = 0, frame_h = 0;
    bool frame_fresh = false;
};

/** Waits for a condition of the producer side in short steps. Between the steps it lets go of the
 *  queue and runs the sys GPU wait hook, so a host whose guest thread owns the GPU serves the
 *  device while it waits and the raster thread can finish a readback it blocks on. */
template <class Done> void wait_serving(Queue &q, std::unique_lock<std::mutex> &guard, Done done) {
    while (!host::wait_producer(q.wake_producer, guard, done)) {
        guard.unlock();
        sys::gpu_run_wait_hook();
        guard.lock();
    }
}

/** Returns the one queue. It is never destroyed, so a thread still blocked at process exit finds
 *  its state intact. */
Queue &queue() {
    static Queue *q = new Queue();
    return *q;
}

/** Stops the process on a misuse of the queue, because a wrong order would corrupt the frame. */
[[noreturn]] void fatal(const char *message) {
    dfs_write_text(stderr, "gs queue: %s\n", message);
    std::abort();
}

/** Hands one item to the sink the way its kind says. */
void run_item(const Sink &sink, const Item &item) {
    switch (item.kind) {
    case Kind::Gif:
        sink.gif(item.data.data(), static_cast<uint32_t>(item.data.size() / kQuadwordBytes),
                 item.path);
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

/** Runs the raster thread until the queue stops with nothing left to run. */
void raster_main() {
    Queue &q = queue();
    do {
        std::unique_lock<std::mutex> guard(q.lock);
        q.wake_raster.wait(guard, [&] { return !q.pending.empty() || q.stopping; });
    } while (run_pending());
}

/** Appends one item, waiting while the ring is full. A single item larger than the ring is taken
 *  when the ring is empty, so it can never wait forever. */
uint64_t enqueue(Kind kind, int path, uint32_t offset, uint64_t value,
                 std::span<const uint8_t> payload) {
    Queue &q = queue();
    std::unique_lock<std::mutex> guard(q.lock);
    if (!q.running) {
        fatal("a push before start");
    }
    auto room = [&] {
        return q.in_flight_bytes == 0 || q.in_flight_bytes + payload.size() <= kRingBytes;
    };
    if (!room()) {
        const uint64_t waited_from = host::now_ns();
        wait_serving(q, guard, room);
        q.ring_ns.fetch_add(host::now_ns() - waited_from, std::memory_order_relaxed);
        q.ring_count.fetch_add(1, std::memory_order_relaxed);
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

bool run_pending() {
    Queue &q = queue();
    {
        std::lock_guard<std::mutex> guard(q.lock);
        if (q.pending.empty()) {
            return false;
        }
        q.work.swap(q.pending);
    }
    const uint64_t start = host::now_ns();
    size_t bytes = 0;
    for (const Item &item : q.work) {
        const uint64_t began = host::now_ns();
        run_item(q.sink, item);
        const uint64_t took = host::now_ns() - began;
        const size_t k = static_cast<size_t>(item.kind);
        q.kind_ns[k].fetch_add(took, std::memory_order_relaxed);
        q.kind_items[k].fetch_add(1, std::memory_order_relaxed);
        if (took > q.kind_max_ns[k].load(std::memory_order_relaxed)) {
            q.kind_max_ns[k].store(took, std::memory_order_relaxed);
        }
        bytes += item.data.size();
    }
    q.gif_bytes.fetch_add(bytes, std::memory_order_relaxed);
    q.busy_ns.fetch_add(host::now_ns() - start, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> guard(q.lock);
        q.done += q.work.size();
        q.in_flight_bytes -= bytes;
        for (Item &item : q.work) {
            if (q.spare.size() < kSpareBuffers && item.data.capacity()) {
                q.spare.push_back(std::move(item));
            }
        }
    }
    q.work.clear();
    q.wake_producer.notify_all();
    return true;
}

void set_sink(const Sink &sink) {
    Queue &q = queue();
    std::lock_guard<std::mutex> guard(q.lock);
    if (q.running) {
        fatal("set_sink while the raster thread runs");
    }
    if (!sink.gif || !sink.priv || !sink.present) {
        fatal("set_sink with a missing member");
    }
    q.sink = sink;
}

void start() {
    Queue &q = queue();
    std::lock_guard<std::mutex> guard(q.lock);
    if (q.running) {
        fatal("start while the raster thread runs");
    }
    if (!q.sink.gif) {
        fatal("start before set_sink");
    }
    q.stopping = false;
    q.pushed = q.done = 0;
    q.in_flight_bytes = 0;
    q.running = true;
    host::start_raster(raster_main);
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
    const uint64_t waited_from = host::now_ns();
    wait_serving(q, guard, [&] { return q.done >= sequence; });
    q.drain_ns.fetch_add(host::now_ns() - waited_from, std::memory_order_relaxed);
    q.drain_count.fetch_add(1, std::memory_order_relaxed);
}

void stop() {
    Queue &q = queue();
    drain();
    {
        std::lock_guard<std::mutex> guard(q.lock);
        q.stopping = true;
    }
    q.wake_raster.notify_all();
    host::join_raster();
    std::lock_guard<std::mutex> guard(q.lock);
    q.running = false;
}

void push_gif(std::span<const uint8_t> quadwords, int path) {
    if (quadwords.size() % kQuadwordBytes) {
        fatal("a GIF push that is not whole quadwords");
    }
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
    if (!q.interrupts.load(std::memory_order_relaxed)) {
        return 0;
    }
    return q.interrupts.exchange(0, std::memory_order_acq_rel);
}

void raise_interrupts(uint32_t csr_bits) {
    queue().interrupts.fetch_or(csr_bits, std::memory_order_acq_rel);
}

ProducerWaits producer_waits() {
    const Queue &q = queue();
    return {q.ring_ns.load(), q.ring_count.load(), q.drain_ns.load(), q.drain_count.load()};
}

void write_stats(std::FILE *out) {
    Queue &q = queue();
    const ProducerWaits waits = producer_waits();
    static const char *const names[kKindCount] = {"gif", "priv", "present", "barrier"};
    constexpr uint64_t ms = dfs::sys::kNsPerMillisecond;
    dfs_write_text(out,
                   "gs raster: gif bytes %llu, producer waited %llu ms in %llu stalls and "
                   "%llu ms in %llu drains\n",
                   static_cast<unsigned long long>(q.gif_bytes.load()),
                   static_cast<unsigned long long>(waits.ring_ns / ms),
                   static_cast<unsigned long long>(waits.ring_count),
                   static_cast<unsigned long long>(waits.drain_ns / ms),
                   static_cast<unsigned long long>(waits.drain_count));
    for (size_t k = 0; k < kReportedKinds; ++k) {
        dfs_write_text(out, "gs raster: %s items %llu total %llu ms max %llu ms\n", names[k],
                       static_cast<unsigned long long>(q.kind_items[k].load()),
                       static_cast<unsigned long long>(q.kind_ns[k].load() / ms),
                       static_cast<unsigned long long>(q.kind_max_ns[k].load() / ms));
    }
}

uint64_t take_busy_ns() {
    return queue().busy_ns.exchange(0, std::memory_order_relaxed);
}

void publish_frame(const sys::GpuDisplay &display, int width, int height) {
    Queue &q = queue();
    std::lock_guard<std::mutex> guard(q.frame_lock);
    q.frame = display;
    q.frame_w = width;
    q.frame_h = height;
    q.frame_fresh = true;
}

bool take_frame(const std::function<void(const sys::GpuDisplay &, int, int)> &sink) {
    Queue &q = queue();
    sys::GpuDisplay display;
    int width = 0, height = 0;
    {
        std::lock_guard<std::mutex> guard(q.frame_lock);
        if (!q.frame_fresh) {
            return false;
        }
        display = q.frame;
        width = q.frame_w;
        height = q.frame_h;
        q.frame_fresh = false;
    }
    sink(display, width, height);
    return true;
}
} // namespace dfs::gs
