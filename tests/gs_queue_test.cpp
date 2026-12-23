// SPDX-License-Identifier: GPL-3.0-or-later
// The GS raster queue against a recording sink: order, drain, barrier, present, interrupt take and
// back pressure. No GS state is touched.
#include "dfs_check.h"
#include "gs/gs_queue.h"
#include "sys/sys_gpu.h"
#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

// The queue test builds the queue source alone, so it stands in for the sys GPU queue and counts
// the times a waiting producer ran the wait hook.
namespace dfs::sys {
std::atomic<int> g_hook_runs{0};
void gpu_run_wait_hook() {
    g_hook_runs.fetch_add(1);
}
} // namespace dfs::sys

namespace {
std::vector<std::string> g_seen;
std::atomic<bool> g_gate_closed{false};
std::atomic<int> g_gifs_run{0};

void sink_gif(const uint8_t *data, uint32_t count, int path) {
    while (g_gate_closed.load())
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    g_seen.push_back("gif" + std::to_string(path) + ":" + std::to_string(count) + ":" +
                     std::to_string(count ? data[0] : 0));
    g_gifs_run.fetch_add(1);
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

void order_and_drain() {
    std::vector<uint8_t> one(16, 5), two(32, 6);
    dfs::gs::push_gif(one, 3);
    dfs::gs::push_priv(0x80, 9);
    dfs::gs::push_gif(two, 1);
    dfs::gs::push_present(4);
    dfs::gs::drain();
    const std::vector<std::string> want = {"gif3:1:5", "priv128:9", "gif1:2:6", "present4"};
    CHECK(g_seen == want);
    CHECK(dfs::gs::take_busy_ns() > 0);
    CHECK(dfs::gs::take_busy_ns() == 0);
}

void frames() {
    dfs::sys::GpuDisplay got;
    int w = 0, h = 0;
    auto sink = [&](const dfs::sys::GpuDisplay &display, int width, int height) {
        got = display;
        w = width;
        h = height;
    };
    CHECK(dfs::gs::take_frame(sink)); // the field of the order test
    CHECK(w == 2 && h == 2 && got.target == 7 && got.source.w == 2 && got.field == 4);
    CHECK(!dfs::gs::take_frame(sink));
    dfs::gs::push_present(5);
    dfs::gs::push_present(6);
    dfs::gs::drain();
    CHECK(dfs::gs::take_frame(sink) && got.field == 6); // only the newest display is kept
    CHECK(!dfs::gs::take_frame(sink));
}

void interrupts() {
    std::vector<uint8_t> one(16, 1);
    CHECK(dfs::gs::take_interrupts() == 0);
    dfs::gs::push_gif(one, 7);
    dfs::gs::drain();
    CHECK(dfs::gs::take_interrupts() == 2);
    CHECK(dfs::gs::take_interrupts() == 0);
}

void back_pressure() {
    constexpr size_t kChunk = 2u << 20; // two chunks fill the ring, the third must wait
    std::vector<uint8_t> big(kChunk, 8);
    g_gifs_run = 0;
    g_gate_closed = true;
    std::atomic<int> pushed{0};
    std::thread producer([&] {
        for (int i = 0; i < 3; ++i) {
            dfs::gs::push_gif(big, 2);
            pushed.fetch_add(1);
        }
    });
    // A loaded host may start the producer late, so wait for the two pushes the ring takes before
    // it looks for the third that must block.
    for (int wait = 0; wait < 2000 && pushed.load() < 2; ++wait)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    CHECK(pushed.load() == 2);
    CHECK(g_gifs_run.load() == 0);
    // The producer that waits on the full ring runs the GPU wait hook while it waits.
    CHECK(dfs::sys::g_hook_runs.load() > 0);
    g_gate_closed = false;
    producer.join();
    dfs::gs::drain();
    CHECK(pushed.load() == 3 && g_gifs_run.load() == 3);
}

// A drain waits the same way: with the gate closed the hook runs until the raster catches up.
void drain_serves_the_device() {
    std::vector<uint8_t> one(16, 4);
    g_gate_closed = true;
    dfs::gs::push_gif(one, 2);
    dfs::sys::g_hook_runs = 0;
    std::thread opener([] {
        const auto began = std::chrono::steady_clock::now();
        while (dfs::sys::g_hook_runs.load() == 0 &&
               std::chrono::steady_clock::now() - began < std::chrono::seconds(2))
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        g_gate_closed = false;
    });
    dfs::gs::drain();
    opener.join();
    CHECK(dfs::sys::g_hook_runs.load() > 0);
}

void restart() {
    dfs::gs::stop();
    CHECK(!dfs::gs::running());
    dfs::gs::start();
    CHECK(dfs::gs::running());
    std::vector<uint8_t> one(16, 2);
    g_seen.clear();
    dfs::gs::push_gif(one, 0);
    dfs::gs::drain();
    CHECK(g_seen.size() == 1);
}
} // namespace

int main() {
    test_begin();
    dfs::gs::set_sink({sink_gif, sink_priv, sink_present});
    dfs::gs::start();
    order_and_drain();
    frames();
    interrupts();
    back_pressure();
    drain_serves_the_device();
    restart();
    dfs::gs::stop();
    return test_finish();
}
