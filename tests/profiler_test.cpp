// SPDX-License-Identifier: GPL-3.0-or-later
// The profile of a run. A build with the profiler proves that zones, stacks, C++ memory and draws
// reach the files under the right owner. Every other build proves that nothing of it is there.
#include "sys/sys_telemetry.h"
#include "sys/sys_time.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

#if MOTECH_PROFILE
#include "fakes/scratch_folder.h"
#include <chrono>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <thread>
#include <ucontext.h>
#include <vector>

namespace {
constexpr size_t kBytes = 4096;
constexpr size_t kStackBytes = 256 * 1024;

/** Fails and prints the text when a file does not hold it. */
void check_has(const std::string &file, const std::string &wanted) {
    if (file.find(wanted) == std::string::npos) {
        std::fprintf(stderr, "missing: %s\n", wanted.c_str());
        assert(false);
    }
}

/** The seconds that the profile holds for a zone. */
double zone_seconds(const std::string &metrics, const std::string &zone) {
    const std::string sample = "motech_zone_seconds_sum{zone=\"" + zone + "\"";
    check_has(metrics, sample);
    const size_t labels_end = metrics.find("} ", metrics.find(sample));
    assert(labels_end != std::string::npos);
    return std::stod(metrics.substr(labels_end + 2));
}

/** Work that is large enough for a sled and that no optimizer drops. */
uint64_t profiled_work(std::vector<uint64_t> &values) {
    std::iota(values.begin(), values.end(), values.back());
    uint64_t sum = 0;
    for (size_t i = 1; i < values.size(); ++i) {
        values[i] ^= values[i - 1] << (i % 7);
        values[i] += values[i / 2] * 31 + (values[i] >> 5);
        sum += values[i] % 1000003;
        if (sum % 5 == 0) {
            sum ^= values[i];
        }
    }
    return sum;
}

ucontext_t g_home, g_guest;

/** A guest thread: a zone of its own that sleeps through no time of the zone around the switch. */
void guest_main() {
    MOTECH_PROFILE_BEGIN(zone, "Guest Run", MOTECH_PROFILE_TAG_GAME, MOTECH_PROFILE_CPU);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    MOTECH_PROFILE_END(zone);
    MOTECH_PROFILE_STACK(nullptr);
    swapcontext(&g_guest, &g_home);
}

/** Runs the guest thread on a stack of its own, as the kernel does. */
void run_guest(std::vector<char> &stack) {
    getcontext(&g_guest);
    g_guest.uc_stack.ss_sp = stack.data();
    g_guest.uc_stack.ss_size = stack.size();
    g_guest.uc_link = nullptr;
    makecontext(&g_guest, guest_main, 0);
    MOTECH_PROFILE_STACK(&g_guest);
    swapcontext(&g_home, &g_guest);
}

/** Marks one field with memory, draws, a guest thread and work. */
uint64_t run_field(std::vector<char> &stack, std::vector<uint64_t> &values) {
    MOTECH_PROFILE_BEGIN(zone, "Host Field", MOTECH_PROFILE_TAG_PHYSICS, MOTECH_PROFILE_CPU);
    auto kept = std::make_unique<std::vector<char>>(kBytes);
    MOTECH_PROFILE_COUNT(MOTECH_PROFILE_DRAWS, 7);
    run_guest(stack);
    uint64_t (*volatile work)(std::vector<uint64_t> &) = profiled_work; // never inlined
    const uint64_t sum = work(values) + kept->size();
    kept.reset();
    MOTECH_PROFILE_END(zone);
    MOTECH_PROFILE_FRAME_END();
    return sum;
}

void profile_of_a_run() {
    const dfs::test::ScratchFolder scratch("df-profiler");
    std::vector<char> stack(kStackBytes);
    std::vector<uint64_t> values(1 << 12, 3);
    const dfs::sys::ProfileSession session(scratch.path(), "0123abc", dfs::sys::kNtscFieldNs);
    // One profile runs at a time.
    bool refused = false;
    try {
        const dfs::sys::ProfileSession second(scratch.path() / "second", "0123abc", 1);
    } catch (const std::runtime_error &) {
        refused = true;
    }
    assert(refused);
    const auto start = std::chrono::steady_clock::now();
    const uint64_t sum = run_field(stack, values) + run_field(stack, values);
    const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
    assert(sum != 0);
    assert(dfs::sys::close_profile());
    assert(dfs::sys::close_profile()); // nothing runs any more

    const std::string metrics = dfs::test::read_file(session.folder() / "metrics.txt");
    check_has(metrics, "target_info{service_name=\"dutyfree2000\"} 1\n");
    check_has(metrics, "motech_frames_total 2\n");
    check_has(metrics, "motech_gpu_draws_total 14\n");
    check_has(metrics, "motech_profiler_lost_total 0\n");
    // Two vectors of 4096 bytes and the two objects that own them.
    const size_t bytes = 2 * (kBytes + sizeof(std::vector<char>));
    check_has(metrics, "motech_heap_allocated_bytes_total{owner=\"physics\"} " +
                           std::to_string(bytes) + "\n");
    check_has(metrics, "motech_heap_live_bytes{owner=\"physics\"} 0\n");
    // The guest slept 40 ms on its own stack. The field around the switch does not hold them, so
    // the two zones never count the same time twice.
    const double guest = zone_seconds(metrics, "Guest Run");
    const double host = zone_seconds(metrics, "Host Field");
    assert(guest >= 0.040);
    assert(host > 0 && host + guest <= elapsed.count());
    const std::string lines = dfs::test::read_file(session.folder() / "spans.jsonl");
    check_has(lines, "\"Commit\":\"0123abc\"");
    check_has(lines, "\"Action\":\"Guest Run\",\"Owner\":\"game\"");
    check_has(lines, "profiled_work");
    check_has(lines, "\"OverBudget\":true");
}
} // namespace

int main() {
    profile_of_a_run();
    std::printf("profiler ok\n");
    return 0;
}

#else

#define TEXT_OF(...) #__VA_ARGS__
#define EXPANDED(...) TEXT_OF(__VA_ARGS__)

int main() {
    // The macros are empty, and an argument that would not compile proves that none is evaluated.
    assert(!std::strcmp(EXPANDED(MOTECH_PROFILE_BEGIN(zone, "Host Field", 1, 1)), "((void)0)"));
    assert(!std::strcmp(EXPANDED(MOTECH_PROFILE_STACK(nullptr)), "((void)0)"));
    MOTECH_PROFILE_COUNT(MOTECH_PROFILE_DRAWS, no_such_name++);
    std::printf("no profiler in this build\n");
    return 0;
}

#endif
