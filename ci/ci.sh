#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The whole test gate, the same on every host and on GitHub.
#   ci/ci.sh            repository hygiene
#   ci/ci.sh guard      the above, then the MoTech guard test on the headless preset
#   ci/ci.sh <preset>   the first, then configure, build and ctest for a CMake preset
# Presets: default, headless, release, sanitize, tidy.
# sanitize builds at -O1. ASan checks the accesses left after optimization, so a bad read or write that
# the compiler removes as unused goes unreported. UBSan adds its checks before optimization.
# Optional environment:
#   JOBS                      build width (default: all cores)
#   DF_SHIMMY_DIR             local Shimmy checkout for offline builds
#   DF_SDL3_DIR               local SDL3 checkout for offline builds (with DF_SHIMMY_DIR the configure is offline)
#   DF_MOTECH_DIR             local MoTech checkout at the pinned commit for offline builds
#   DF_JOLT_DIR               local Jolt Physics checkout at the commit MoTech pins
#   DF_OZZ_DIR                local ozz-animation checkout at the commit MoTech pins
#   CUF_THINLTO_CACHE_DIR     shared lld ThinLTO cache (default: the build dir)
# ccache is used when installed, unless CMAKE_C_COMPILER_LAUNCHER names another launcher.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$ROOT"

# ---- Shared steps -----------------------------------------------------------

jobs() {
    echo "${JOBS:-$(nproc 2>/dev/null || getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)}"
}

# Use ccache as the compiler launcher when it is installed and the environment names no launcher of its own.
setup_ccache() {
    CCACHE_ARGS=()
    if [ -z "${CMAKE_C_COMPILER_LAUNCHER:-}" ] && command -v ccache >/dev/null 2>&1; then
        export CCACHE_DIR="${CCACHE_DIR:-$HOME/.ccache}"
        export CCACHE_MAXSIZE="${CCACHE_MAXSIZE:-1G}"
        export CCACHE_COMPILERCHECK="%compiler% -v"
        export CCACHE_NOHASHDIR=1
        export CCACHE_BASEDIR="$ROOT"
        CCACHE_ARGS=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
    fi
}

# ---- Game specific steps ----------------------------------------------------

# Build and run the repository hygiene test.
run_hygiene() {
    local out="$ROOT/.scratch/ci"
    mkdir -p "$out"
    g++ -std=c++20 tests/repo_hygiene_test.cpp -o "$out/repo_hygiene_test"
    "$out/repo_hygiene_test"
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
    cmake --preset "$preset" "${args[@]}"
}

# Configure, build and test one CMake preset.
run_preset() {
    local preset=$1 n
    n=$(jobs)
    configure_preset "$preset"
    cmake --build --preset "$preset" --parallel "$n"
    # Every clang-tidy check and the analyzer, held to the baseline of the guard.
    if [ "$preset" = tidy ]; then
        CMAKE_BUILD_PARALLEL_LEVEL="$n" cmake --build --preset tidy --target motech_tidy_full
    fi
    JOBS="$n" "$ROOT/ci/cache.sh" "$ROOT/.scratch/$preset"
    if command -v ccache >/dev/null 2>&1; then ccache -s; fi
}

# Build the MoTech guard binary and run its CTest entry on the headless preset.
run_guard() {
    configure_preset headless
    cmake --build --preset headless --target motech_guard --parallel "$(jobs)"
    ctest --test-dir "$ROOT/.scratch/headless" --output-on-failure -R '^motech_guard$'
}

main() {
    if [ "$#" -gt 1 ]; then
        echo "usage: ci/ci.sh [guard|preset]" >&2
        return 2
    fi
    setup_ccache
    run_hygiene
    if [ "$#" -eq 1 ] && [ "$1" = "guard" ]; then
        run_guard
    elif [ "$#" -eq 1 ]; then
        run_preset "$1"
    fi
    echo "Gate passed"
}

main "$@"
