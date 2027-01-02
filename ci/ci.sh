#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The whole test gate, the same on every host and on GitHub.
#   ci/ci.sh            repository hygiene
#   ci/ci.sh guard      the above, then the MoTech guard test on the headless preset
#   ci/ci.sh changed    the first, then clang-tidy on the files that differ from main, on the tidy preset
#   ci/ci.sh duration   the first, then every unit test of a release build alone within 100 ms of CPU time
#   ci/ci.sh budget     the first, then the render counter budgets of a frame, on the profile preset
#   ci/ci.sh send       the first, then the guard, the CPU time gate, one thread against many, the presenter thread and the render budgets
#   ci/ci.sh threads    the first, then the frame times of 1 to all cores from a release build
#   ci/ci.sh <preset>   the first, then configure, build and ctest for a CMake preset
# Presets: default, headless, release, sanitize, tsan, profile, tidy.
# Each build runs the tests only it can fail. default (GCC) and sanitize (Clang) run them all. headless runs
# the tests whose program changes without the windowing packages. tidy is the Clang build that sanitize
# already tests, so it runs none. tsan builds and runs only the tests that start threads, on the thread
# sanitizer of Clang, with every library of the game instrumented too.
# sanitize builds at -O1. ASan checks the accesses left after optimization, so a bad read or write that
# the compiler removes as unused goes unreported. UBSan adds its checks before optimization.
# Optional environment:
#   JOBS                      build width (default: all cores)
#   BENCH_REPEATS             runs of each setting of threads (default: 10)
#   DF_SHIMMY_DIR             local Shimmy checkout for offline builds
#   DF_SDL3_DIR               local SDL3 checkout for offline builds (with DF_SHIMMY_DIR the configure is offline)
#   DF_MOTECH_DIR             local MoTech checkout at the pinned commit for offline builds
#   DF_JOLT_DIR               local Jolt Physics checkout at the commit MoTech pins
#   DF_OZZ_DIR                local ozz-animation checkout at the commit MoTech pins
#   DF_OGG_DIR                local libogg checkout at the commit cmake/vorbis.cmake pins
#   DF_VORBIS_DIR             local libvorbis checkout at the commit cmake/vorbis.cmake pins
#   CUF_THINLTO_CACHE_DIR     shared lld ThinLTO cache (default: the build dir)
# ccache is used when installed, unless CMAKE_C_COMPILER_LAUNCHER names another launcher. A configured cache
# folder is kept as it is.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$ROOT"

# ---- Shared steps -----------------------------------------------------------

jobs() {
    echo "${JOBS:-$(nproc 2>/dev/null || getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)}"
}

# Use ccache as the compiler launcher when it is installed and the environment names no launcher of its own.
# A machine whose ccache configuration names a cache folder keeps its folder, size and compiler check.
# Without one, the cache is $HOME/.ccache, which the GitHub workflows save.
setup_ccache() {
    CCACHE_ARGS=()
    if [ -z "${CMAKE_C_COMPILER_LAUNCHER:-}" ] && command -v ccache >/dev/null 2>&1; then
        local config
        config=$(env -u CCACHE_DIR ccache -p)
        if grep -q '^(default) cache_dir ' <<<"$config"; then
            export CCACHE_DIR="${CCACHE_DIR:-$HOME/.ccache}"
            export CCACHE_MAXSIZE="${CCACHE_MAXSIZE:-1G}"
            export CCACHE_COMPILERCHECK="%compiler% -v"
        fi
        export CCACHE_NOHASHDIR=1
        export CCACHE_BASEDIR="$ROOT"
        CCACHE_ARGS=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
    fi
}

# ---- Game specific steps ----------------------------------------------------

# The host input and frame timing tests. Both fake their host, so this preset proves the build without
# windowing packages and runs them.
HEADLESS_TESTS='^(window_input|frame_timing)$'

# Build and run the repository hygiene gate. The compile goes through the launcher the environment names,
# which caches a compile and not a link, so the two are separate calls.
run_hygiene() {
    local out="$ROOT/.scratch/ci" launcher=()
    mkdir -p "$out"
    IFS=';' read -ra launcher <<<"${CMAKE_CXX_COMPILER_LAUNCHER:-}"
    ${launcher[@]+"${launcher[@]}"} g++ -std=c++20 -c tools/df_hygiene.cpp -o "$out/df_hygiene.o"
    g++ "$out/df_hygiene.o" -o "$out/df_hygiene"
    "$out/df_hygiene"
}

# Configure one CMake preset with the shared cache and offline arguments.
configure_preset() {
    local preset=$1 n
    n=$(jobs)
    export JOBS="$n"
    local args=(${CCACHE_ARGS[@]+"${CCACHE_ARGS[@]}"} "-DCUF_JOBS=$n")
    [ -z "${DF_SHIMMY_DIR:-}" ] || args+=("-DDF_SHIMMY_DIR=$DF_SHIMMY_DIR")
    [ -z "${DF_SDL3_DIR:-}" ] || args+=("-DDF_SDL3_DIR=$DF_SDL3_DIR")
    [ -z "${DF_MOTECH_DIR:-}" ] || args+=("-DMOTECH_SOURCE_DIR=$DF_MOTECH_DIR")
    [ -z "${DF_JOLT_DIR:-}" ] || args+=("-DFETCHCONTENT_SOURCE_DIR_JOLTPHYSICS=$DF_JOLT_DIR")
    [ -z "${DF_OZZ_DIR:-}" ] || args+=("-DFETCHCONTENT_SOURCE_DIR_OZZ=$DF_OZZ_DIR")
    [ -z "${DF_OGG_DIR:-}" ] || args+=("-DFETCHCONTENT_SOURCE_DIR_OGG=$DF_OGG_DIR")
    [ -z "${DF_VORBIS_DIR:-}" ] || args+=("-DFETCHCONTENT_SOURCE_DIR_VORBIS=$DF_VORBIS_DIR")
    cmake --preset "$preset" "${args[@]}" "${@:2}"
}

# Build the tests that start threads on the thread sanitizer and run them. A race fails its test. The audio path
# test has an operator new of its own, which the sanitizer cannot link, so the race test covers that path.
THREADED_TESTS='^(thread_parity|thread_race_.*|threads|audio_lifecycle|music|mixer_[0-9]+|gpu_queue|gs_queue|present|present_latency|present_latency_thread)$'
THREADED_TARGETS=(thread_parity_test thread_race_test thread_bench threads_test audio_lifecycle_test music_test
    mixer_test gpu_queue_test gs_queue_test present_test present_latency_test)
run_tsan() {
    cmake --build --preset tsan --parallel "$1" --target "${THREADED_TARGETS[@]}"
    TSAN_OPTIONS="halt_on_error=0:second_deadlock_stack=1:exitcode=66" \
        ctest --test-dir "$ROOT/.scratch/tsan" --output-on-failure --no-tests=error -R "$THREADED_TESTS"
}

# Time the made up game of the thread tests on 1, 2, 4 and all cores against one thread on one core. The settings
# take turns, so a busy moment of the machine does not fall on one of them alone. The lines go to
# .scratch/threads/bench.jsonl, each with the number of cores in front and the seconds of processor time that its cores
# were busy, this run included. What is left after the time of the run itself is the work of other programs.
busy_ticks() {
    awk -v cores="$1" 'BEGIN { split(cores, list, ","); for (i in list) wanted["cpu" list[i]] }
        $1 in wanted { busy += $2 + $3 + $4 + $7 + $8 + $9 } END { print busy }' /proc/stat
}
run_threads() {
    local n repeat cores clock mode allowed chosen before line ticks out="$ROOT/.scratch/threads"
    ticks=$(getconf CLK_TCK)
    n=$(jobs)
    configure_timed
    cmake --build --preset release --parallel "$n" --target thread_bench
    mkdir -p "$out"
    : >"$out/bench.jsonl"
    mapfile -t allowed < <(taskset -cp $$ | sed 's/.*: //' | tr ',' '\n' |
        while IFS=- read -r from to; do seq "$from" "${to:-$from}"; done)
    for repeat in $(seq "${BENCH_REPEATS:-10}"); do
        for clock in free paced; do
            for mode in one-1 many-1 many-2 many-4 "many-${#allowed[@]}"; do
                cores=${mode#*-}
                # With one thread the raster runs only when the guest waits for it, which the console clock never asks.
                if [ "$cores" -gt "${#allowed[@]}" ] || [ "$clock-$mode" = paced-one-1 ]; then continue; fi
                chosen=$(IFS=,; echo "${allowed[*]:0:cores}")
                before=$(busy_ticks "$chosen")
                line=$(taskset -c "$chosen" "$ROOT/.scratch/release/thread_bench" "${mode%-*}" "$clock" 300 140000 2300)
                printf '{"repeat":%s,"cores":%s,"busy_s":%s,"run":%s}\n' "$repeat" "$cores" \
                    "$(awk "BEGIN { print ($(busy_ticks "$chosen") - $before) / $ticks }")" "$line" |
                    tee -a "$out/bench.jsonl"
            done
        done
    done
}

# Configure, build and test one CMake preset.
run_preset() {
    local preset=$1 n
    n=$(jobs)
    configure_preset "$preset"
    if [ "$preset" = tsan ]; then
        run_tsan "$n"
        return
    fi
    cmake --build --preset "$preset" --parallel "$n"
    # Every clang-tidy check and the analyzer, held to the baseline of the guard.
    if [ "$preset" = tidy ]; then
        CMAKE_BUILD_PARALLEL_LEVEL="$n" cmake --build --preset tidy --target motech_tidy_full
    fi
    case $preset in
    tidy) ;;
    headless) JOBS="$n" "$ROOT/ci/cache.sh" "$ROOT/.scratch/$preset" HEAD~1 -R "$HEADLESS_TESTS" ;;
    *) JOBS="$n" "$ROOT/ci/cache.sh" "$ROOT/.scratch/$preset" ;;
    esac
    if command -v ccache >/dev/null 2>&1; then ccache -s; fi
}

# Build the MoTech guard binary of a configured preset and run its CTest entry.
guard_in() {
    local preset=$1
    cmake --build --preset "$preset" --target motech_guard --parallel "$(jobs)"
    ctest --test-dir "$ROOT/.scratch/$preset" --output-on-failure --no-tests=error -R '^motech_guard$'
}

run_guard() {
    configure_preset headless
    guard_in headless
}

# The release tree the CPU time gate runs in. Like the guard it needs no windowing package, so it runs on any
# host that sends.
configure_timed() {
    configure_preset release -DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=ON
}

# Build the configured release tree and hold every unit test to the processor time gate.
time_units() {
    cmake --build --preset release --parallel "$(jobs)"
    cmake --build --preset release --target unit_duration_gate
}

run_duration() {
    configure_timed
    time_units
}

# The guard reads the sources and its tracked config, not the preset, so it runs from the release tree and no
# second tree is configured. It still runs first, so what it refuses ends before the long build. The parity test
# needs more processor time than a unit test may use, so it runs here by name.
run_budget() {
    configure_preset profile -DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=ON
    cmake --build --preset profile --parallel "$(jobs)" --target render_budget_test
    ctest --test-dir "$ROOT/.scratch/profile" --output-on-failure --no-tests=error -R '^render_budget_'
}

run_send() {
    configure_timed
    guard_in release
    time_units
    ctest --test-dir "$ROOT/.scratch/release" --output-on-failure --no-tests=error -R '^(thread_parity|present_latency_thread)$'
    run_budget
}

# clang-tidy on the C and C++ files that differ from the merge base with main. A file may include the
# generated promoted.inc or vu1_synthetic_generated.inc, so those are built first.
run_changed() {
    local base n
    n=$(jobs)
    base=$(git -c safe.directory="$ROOT" for-each-ref --count=1 --format='%(refname)' \
        refs/heads/main 'refs/remotes/*/main')
    if [ -z "$base" ]; then
        echo "ci/ci.sh: changed compares with main, and this tree has no main branch" >&2
        return 1
    fi
    configure_preset tidy "-DMOTECH_TIDY_BASE=$base"
    CMAKE_BUILD_PARALLEL_LEVEL="$n" cmake --build --preset tidy --parallel "$n" \
        --target promoted.inc vu1_synthetic_generated.inc motech_tidy_changed
}

main() {
    if [ "$#" -gt 1 ]; then
        echo "usage: ci/ci.sh [guard|changed|duration|budget|send|threads|preset]" >&2
        return 2
    fi
    setup_ccache
    run_hygiene
    if [ "$#" -eq 1 ] && [ "$1" = "guard" ]; then
        run_guard
    elif [ "$#" -eq 1 ] && [ "$1" = "changed" ]; then
        run_changed
    elif [ "$#" -eq 1 ] && [ "$1" = "duration" ]; then
        run_duration
    elif [ "$#" -eq 1 ] && [ "$1" = "budget" ]; then
        run_budget
    elif [ "$#" -eq 1 ] && [ "$1" = "send" ]; then
        run_send
    elif [ "$#" -eq 1 ] && [ "$1" = "threads" ]; then
        run_threads
    elif [ "$#" -eq 1 ]; then
        run_preset "$1"
    fi
    echo "Gate passed"
}

main "$@"
