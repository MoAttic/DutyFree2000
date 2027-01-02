// SPDX-License-Identifier: GPL-3.0-or-later
// The program of the Tiny benchmark:
//   df_tiny_bench [--frames N] [--warm N] [--width N] [--height N] [--scale PERCENT] [--threads N]
// --frames counts every frame drawn, and the first --warm of them are not measured.
// It prints one line about the scene and one line of numbers.
#include "df_tiny_bench.h"
#include "sys/sys_report.h"
#include <charconv>
#include <exception>
#include <optional>
#include <string_view>

namespace {
constexpr int kExitFailure = 1;
constexpr int kExitUsage = 2;

/** Reads a whole number above zero. */
std::optional<int> number_of(std::string_view text) {
    int value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    const bool whole = error == std::errc{} && end == text.data() + text.size();
    return whole && value > 0 ? std::optional(value) : std::nullopt;
}

/** Puts an option into the run. False for a name or a number that is none. */
bool apply(df::TinyBench &bench, std::string_view name, std::string_view text) {
    const std::optional<int> value = number_of(text);
    if (!value) {
        return false;
    }
    if (name == "--frames") {
        bench.frames = uint32_t(*value);
    } else if (name == "--warm") {
        bench.warm_frames = size_t(*value);
    } else if (name == "--width") {
        bench.output.w = *value;
    } else if (name == "--height") {
        bench.output.h = *value;
    } else if (name == "--scale") {
        bench.scale_percent = *value;
    } else if (name == "--threads") {
        bench.threads = uint32_t(*value);
    } else {
        return false;
    }
    return true;
}
} // namespace

/** Reads the options, draws the scene and prints what it measured. */
int main(int argc, char **argv) {
    df::TinyBench bench;
    for (int i = 1; i < argc; i += 2) {
        if (i + 1 >= argc || !apply(bench, argv[i], argv[i + 1])) {
            dfs_write_text(stderr, "usage: df_tiny_bench [--frames N] [--warm N] [--width N] "
                                   "[--height N] [--scale PERCENT] [--threads N]\n");
            return kExitUsage;
        }
    }
    try {
        const MoTechTinyResult run = df::run_tiny_bench(bench);
        dfs_write_text(stdout,
                       "tiny: renderer=software output=%dx%d scale=%d%% threads=%u triangles=%llu "
                       "pictures=%016llx\n",
                       bench.output.w, bench.output.h, bench.scale_percent, bench.threads,
                       static_cast<unsigned long long>(run.triangles),
                       static_cast<unsigned long long>(run.pictures));
        dfs_write_text(stdout, "%s", dfs::sys::benchmark_line(run.numbers).c_str());
        return 0;
    } catch (const std::exception &error) {
        dfs_write_text(stderr, "df_tiny_bench: %s\n", error.what());
        return kExitFailure;
    }
}
