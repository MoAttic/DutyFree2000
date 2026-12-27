// SPDX-License-Identifier: GPL-3.0-or-later
// The GS raster queue against a recording sink and a faked host: order, drain, barrier, present,
// interrupt take, back pressure and restart. The fake host runs the raster on this thread when the
// producer waits, so nothing sleeps and no thread runs. No GS state is touched.
#include "dfs_check.h"
#include "gs/gs_queue.h"
#include "gs/gs_queue_host.h"
#include "sys/sys_gpu.h"
#include <string>
#include <vector>

namespace {
/** The faked host: its clock, the raster body and what the producer met while it waited. */
struct FakeHost {
    uint64_t now = 0;
    void (*raster)() = nullptr;
    int starts = 0, joins = 0;
    bool stalled = false;   /**< The raster makes no progress while set. */
    int hook_runs = 0;      /**< Times a waiting producer ran the GPU wait hook. */
    size_t run_at_hook = 0; /**< Items the sink had seen at the first hook run. */
};
constexpr uint64_t kClockStepNs = 10;
FakeHost g_host;
std::vector<std::string> g_seen;
} // namespace

namespace dfs::gs::host {
uint64_t now_ns() {
    return g_host.now += kClockStepNs;
}
void start_raster(void (*body)()) {
    ++g_host.starts;
    g_host.raster = body;
}
// The stopped queue has nothing left, so the raster body returns at once.
void join_raster() {
    ++g_host.joins;
    g_host.raster();
}
bool wait_producer(std::condition_variable &, std::unique_lock<std::mutex> &guard,
                   const std::function<bool()> &done) {
    if (!g_host.stalled) {
        guard.unlock();
        (void)run_pending();
        guard.lock();
    }
    return done();
}
} // namespace dfs::gs::host

namespace dfs::sys {
// The device catches up once the waiting producer served it.
void gpu_run_wait_hook() {
    if (g_host.hook_runs++ == 0) {
        g_host.run_at_hook = g_seen.size();
    }
    g_host.stalled = false;
}
} // namespace dfs::sys

namespace {
void sink_gif(const uint8_t *data, uint32_t count, int path) {
    g_seen.push_back("gif" + std::to_string(path) + ":" + std::to_string(count) + ":" +
                     std::to_string(count ? data[0] : 0));
    if (path == 7)
        dfs::gs::raise_interrupts(2);
}
void sink_priv(uint32_t offset, uint64_t value) {
    g_seen.push_back("priv" + std::to_string(offset) + ":" + std::to_string(value));
}
void sink_present(uint64_t field) {
    g_seen.push_back("present" + std::to_string(field));
    dfs::sys::GpuDisplay display;
    display.target = 7;
    display.source = {0, 0, 2, 2};
    display.field = field;
    dfs::gs::publish_frame(display, 2, 2);
}

/** Starts the queue on a fresh fake, and stops it at the end of the behaviour. */
struct Started {
    Started() {
        g_host = {};
        g_seen.clear();
        dfs::gs::start();
        (void)dfs::gs::take_busy_ns();
    }
    ~Started() {
        dfs::gs::stop();
        dfs::gs::take_frame([](const dfs::sys::GpuDisplay &, int, int) {});
    }
};

void runs_the_items_in_push_order() {
    const Started queue;
    const std::vector<uint8_t> one(16, 5), two(32, 6);
    dfs::gs::push_gif(one, 3);
    dfs::gs::push_priv(0x80, 9);
    dfs::gs::push_gif(two, 1);
    dfs::gs::push_present(4);
    CHECK(g_seen.empty());
    dfs::gs::drain();
    const std::vector<std::string> want = {"gif3:1:5", "priv128:9", "gif1:2:6", "present4"};
    CHECK(g_seen == want);
}

// One item is timed with two reads of the clock, and the batch with two more around them.
void counts_the_busy_time_once() {
    const Started queue;
    dfs::gs::push_priv(0, 1);
    dfs::gs::drain(); // the write and the barrier
    CHECK(dfs::gs::take_busy_ns() == 5 * kClockStepNs);
    CHECK(dfs::gs::take_busy_ns() == 0);
}

void hands_out_only_the_newest_frame() {
    const Started queue;
    dfs::sys::GpuDisplay got;
    int w = 0, h = 0;
    const auto sink = [&](const dfs::sys::GpuDisplay &display, int width, int height) {
        got = display;
        w = width;
        h = height;
    };
    CHECK(!dfs::gs::take_frame(sink));
    dfs::gs::push_present(5);
    dfs::gs::push_present(6);
    dfs::gs::drain();
    CHECK(dfs::gs::take_frame(sink) && got.field == 6);
    CHECK(w == 2 && h == 2 && got.target == 7 && got.source.w == 2);
    CHECK(!dfs::gs::take_frame(sink));
}

void takes_an_interrupt_once() {
    const Started queue;
    const std::vector<uint8_t> one(16, 1);
    CHECK(dfs::gs::take_interrupts() == 0);
    dfs::gs::push_gif(one, 7);
    dfs::gs::drain();
    CHECK(dfs::gs::take_interrupts() == 2);
    CHECK(dfs::gs::take_interrupts() == 0);
}

// Two chunks fill the ring, so the third push waits and serves the device until room is free.
void blocks_the_producer_on_a_full_ring() {
    const Started queue;
    const std::vector<uint8_t> big(2u << 20, 8);
    g_host.stalled = true;
    dfs::gs::push_gif(big, 2);
    dfs::gs::push_gif(big, 2);
    CHECK(g_host.hook_runs == 0);
    dfs::gs::push_gif(big, 2);
    CHECK(g_host.hook_runs == 1 && g_host.run_at_hook == 0);
    CHECK(g_seen.size() == 2); // the third is queued behind the two that made room
    dfs::gs::drain();
    CHECK(g_seen.size() == 3);
}

void serves_the_device_while_it_drains() {
    const Started queue;
    const std::vector<uint8_t> one(16, 4);
    g_host.stalled = true;
    dfs::gs::push_gif(one, 2);
    dfs::gs::drain();
    CHECK(g_host.hook_runs == 1 && g_host.run_at_hook == 0);
    CHECK(g_seen.size() == 1);
}

void stops_and_starts_again() {
    g_host = {};
    g_seen.clear();
    dfs::gs::start();
    CHECK(dfs::gs::running() && g_host.starts == 1);
    dfs::gs::stop();
    CHECK(!dfs::gs::running() && g_host.joins == 1);
    dfs::gs::start();
    CHECK(dfs::gs::running() && g_host.starts == 2);
    const std::vector<uint8_t> one(16, 2);
    dfs::gs::push_gif(one, 0);
    dfs::gs::stop(); // a stop runs what was pushed
    CHECK(g_seen.size() == 1 && g_host.joins == 2);
}
} // namespace

int main() {
    test_begin();
    dfs::gs::set_sink({sink_gif, sink_priv, sink_present});
    runs_the_items_in_push_order();
    counts_the_busy_time_once();
    hands_out_only_the_newest_frame();
    takes_an_interrupt_once();
    blocks_the_producer_on_a_full_ring();
    serves_the_device_while_it_drains();
    stops_and_starts_again();
    return test_finish();
}
