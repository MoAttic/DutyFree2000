// SPDX-License-Identifier: GPL-3.0-or-later
// Times the made up game with one thread or with all, on the processors the caller allows. It is no
// test and holds no limit. The work of a run is the same every time, and only the times change.
//   thread_bench one|many free|paced <fields> <guest rounds> <shapes>
// free runs the fields as fast as they go and shows each one. paced follows the clock of the
// console, and the presenter drops a picture that a newer one overtakes. It prints one JSON line.
#include "fakes/thread_rig.h"
#include "gs/gs_queue.h"
#include "sys/sys_benchmark.h"
#include "sys/sys_frame.h"
#include "sys/sys_threads.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <thread>

using namespace dfs::test;

namespace {
/** The fields before the timing starts, which build the first textures and start every thread. */
constexpr uint64_t kWarmFields = 60;
/** The side of a shape in pixels. Small ones keep the software GPU from taking all the time, which
 * a real GPU would not take either. */
constexpr U kShapeSide = 8;
/** The points of the curve of frame time over a run. */
constexpr size_t kCurvePoints = 24;
/** The nanoseconds of a millisecond and of a second. */
constexpr double kNsPerMs = 1e6, kNsPerS = 1e9;

/** What the counters of the game say at one moment. */
struct Reading {
    std::map<std::string, uint64_t> cpu;
    uint64_t process = 0, at = 0, presenter_wait = 0;
    dfs::gs::ProducerWaits waits;
};

/** Reads every counter. */
Reading read_counters(const RigDisplay &display) {
    Reading now;
    for (const dfs::sys::ThreadTime &time : dfs::sys::thread_times()) {
        now.cpu[time.role] = time.cpu_ns;
    }
    now.process = dfs::sys::process_cpu_ns();
    now.at = dfs::sys::monotonic_ns();
    now.presenter_wait = display.waited_ns();
    now.waits = dfs::gs::producer_waits();
    return now;
}

/** The milliseconds of a span spread over the fields. */
double per_field(uint64_t from, uint64_t to, uint64_t fields) {
    return static_cast<double>(to - from) / kNsPerMs / static_cast<double>(fields);
}

/** Prints the percentiles of a list of times. */
void print_times(const char *name, const std::vector<uint64_t> &times) {
    const dfs::sys::FrameStats stats = dfs::sys::frame_stats(times);
    std::printf(",\"%s_p50_ms\":%.3f,\"%s_p95_ms\":%.3f,\"%s_p99_ms\":%.3f", name,
                static_cast<double>(stats.p50) / kNsPerMs, name,
                static_cast<double>(stats.p95) / kNsPerMs, name,
                static_cast<double>(stats.p99) / kNsPerMs);
}

/** Prints the median frame time of each stretch of the run. */
void print_curve(const std::vector<uint64_t> &frames) {
    std::printf(",\"curve_ms\":[");
    for (size_t i = 0; i < kCurvePoints; ++i) {
        const size_t from = frames.size() * i / kCurvePoints;
        const size_t to = std::max(from + 1, frames.size() * (i + 1) / kCurvePoints);
        const std::vector<uint64_t> part(frames.begin() + static_cast<std::ptrdiff_t>(from),
                                         frames.begin() + static_cast<std::ptrdiff_t>(to));
        std::printf("%s%.3f", i == 0 ? "" : ",",
                    static_cast<double>(dfs::sys::frame_stats(part).p50) / kNsPerMs);
    }
    std::printf("]");
}

/** Prints the frame rate, the frame times and the curve of the pictures shown after a moment. */
void print_frames(const std::vector<ShownPicture> &pictures, uint64_t since) {
    std::vector<uint64_t> frames, show;
    uint64_t before = 0, first = 0;
    for (const ShownPicture &picture : pictures) {
        if (picture.at_ns < since) {
            continue;
        }
        if (before != 0) {
            frames.push_back(picture.at_ns - before);
        } else {
            first = picture.at_ns;
        }
        before = picture.at_ns;
        show.push_back(picture.work_ns);
    }
    if (frames.size() < kCurvePoints) {
        std::fprintf(stderr, "thread bench: too few pictures\n");
        std::exit(1);
    }
    std::printf(",\"pictures\":%zu,\"fps\":%.2f", show.size(),
                static_cast<double>(frames.size()) * kNsPerS / static_cast<double>(before - first));
    print_times("frame", frames);
    print_times("show", show);
    print_curve(frames);
}

/** Prints the processor time and the waits of a field. */
void print_threads(const Reading &from, const Reading &to, uint64_t fields) {
    uint64_t known = 0;
    for (const char *const role :
         {dfs::sys::kGuestRole, dfs::sys::kRasterRole, dfs::sys::kPresenterRole,
          dfs::sys::kAudioRole, dfs::sys::kMusicRole}) {
        const auto value = [role](const Reading &at) {
            const auto found = at.cpu.find(role);
            return found == at.cpu.end() ? uint64_t{0} : found->second;
        };
        known += value(to) - value(from);
        std::printf(",\"%s_ms\":%.4f", role, per_field(value(from), value(to), fields));
    }
    const uint64_t all = to.process - from.process;
    std::printf(",\"other_ms\":%.4f,\"cpu_ms\":%.4f", per_field(std::min(known, all), all, fields),
                per_field(0, all, fields));
    std::printf(",\"raster_wait_ms\":%.4f,\"ring_wait_ms\":%.4f,\"presenter_wait_ms\":%.4f",
                per_field(from.waits.drain_ns, to.waits.drain_ns, fields),
                per_field(from.waits.ring_ns, to.waits.ring_ns, fields),
                per_field(from.presenter_wait, to.presenter_wait, fields));
}

/** Runs the fields and prints the line. */
void measure(ThreadRig &rig, uint64_t fields) {
    rig.run(kWarmFields);
    const Reading from = read_counters(rig.display());
    rig.run(fields);
    const Reading to = read_counters(rig.display());
    rig.finish_pictures();
    const RigSetup &setup = rig.setup();
    std::printf("{\"threads\":\"%s\",\"clock\":\"%s\",\"processors\":%u,\"fields\":%llu,"
                "\"fields_per_s\":%.2f",
                setup.threads == Threads::One ? "one" : "many", setup.realtime ? "paced" : "free",
                std::thread::hardware_concurrency(), static_cast<unsigned long long>(fields),
                static_cast<double>(fields) * kNsPerS / static_cast<double>(to.at - from.at));
    print_frames(rig.display().pictures(), from.at);
    print_threads(from, to, fields);
    const std::vector<uint64_t> queued = rig.display().queue_ns();
    print_times("queue", queued.empty() ? std::vector<uint64_t>{0} : queued);
    std::printf(",\"process_cpu_s\":%.3f}\n",
                static_cast<double>(dfs::sys::process_cpu_ns()) / kNsPerS);
}
} // namespace

int main(int argc, char **argv) {
    const std::span args(argv, static_cast<size_t>(argc));
    if (args.size() != 6) {
        std::fprintf(stderr, "usage: thread_bench one|many free|paced fields rounds shapes\n");
        return 2;
    }
    const auto number = [&](size_t at) { return std::strtoul(args[at], nullptr, 10); };
    RigSetup setup;
    setup.threads = std::string_view(args[1]) == "one" ? Threads::One : Threads::Many;
    setup.realtime = std::string_view(args[2]) == "paced";
    setup.every_picture = !setup.realtime;
    setup.load.rounds = static_cast<U>(number(4));
    setup.load.shapes = static_cast<U>(number(5));
    setup.load.side = kShapeSide;
    const uint64_t fields = number(3);
    ThreadRig::play(setup, [&](ThreadRig &rig) { measure(rig, fields); });
    return 0;
}
