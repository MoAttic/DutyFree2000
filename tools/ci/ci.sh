#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The whole test gate, the same on every host and on GitHub.
#   tools/ci/ci.sh            repository hygiene and commit subjects
#   tools/ci/ci.sh <preset>   the above, then configure, build and ctest for a CMake preset
# Optional environment:
#   JOBS                      build width (default: all cores)
#   CI_BASE_SHA, CI_HEAD_SHA  check only the commits in base..head (default: all of HEAD)
#   DF_SHIMMY_DIR             local Shimmy checkout for offline builds
#   DF_SDL3_DIR               local SDL3 checkout for offline builds
# ccache is used when installed.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
cd "$ROOT"

# ---- Shared steps -----------------------------------------------------------

jobs() {
    echo "${JOBS:-$(nproc 2>/dev/null || getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)}"
}

# Use ccache as the compiler launcher when it is installed.
setup_ccache() {
    CCACHE_ARGS=()
    if command -v ccache >/dev/null 2>&1; then
        export CCACHE_DIR="${CCACHE_DIR:-$HOME/.ccache}"
        export CCACHE_MAXSIZE="${CCACHE_MAXSIZE:-1G}"
        export CCACHE_COMPILERCHECK="%compiler% -v"
        export CCACHE_NOHASHDIR=1
        export CCACHE_BASEDIR="$ROOT"
        CCACHE_ARGS=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
    fi
}

# Each commit subject is conventional and single line, with no attribution trailer.
check_commits() {
    local re='^[a-z]+\([^[:space:]]+\)!?: .+$'
    local range=HEAD
    if [ -n "${CI_BASE_SHA:-}" ] && [ -n "${CI_HEAD_SHA:-}" ]; then
        range="$CI_BASE_SHA..$CI_HEAD_SHA"
    fi
    local sha subj body extra extra_lines
    while IFS= read -r sha; do
        subj=$(git show -s --format=%s "$sha")
        body=$(git show -s --format=%B "$sha")
        extra=$(git show -s --format=%b "$sha")
        if ! [[ "$subj" =~ $re ]] || [ "${#subj}" -gt 100 ]; then
            echo "Commit $sha fails conventional format type(scope): subject (max 100 chars) -> $subj" >&2
            return 1
        fi
        extra_lines=$(printf '%s' "$extra" | grep -c '[^[:space:]]' || true)
        if [ "$extra_lines" -gt 0 ]; then
            echo "Commit $sha must be a single line with no multi-line body" >&2
            return 1
        fi
        if printf '%s\n' "$body" | grep -qiE '^(Co-Authored-By:.*(Claude|Codex|Copilot|Gemini|Anthropic|OpenAI)|Generated with )'; then
            echo "Commit $sha contains disallowed attribution trailer" >&2
            return 1
        fi
    done < <(git rev-list --no-merges "$range")
}

# ---- Game specific steps ----------------------------------------------------

# Build and run the repository hygiene test.
run_hygiene() {
    local out="$ROOT/.scratch/ci"
    mkdir -p "$out"
    g++ -std=c++20 tests/repo_hygiene_test.cpp -o "$out/repo_hygiene_test"
    "$out/repo_hygiene_test"
}

# Configure, build and test one CMake preset.
run_preset() {
    local preset=$1 n
    n=$(jobs)
    local args=(${CCACHE_ARGS[@]+"${CCACHE_ARGS[@]}"})
    [ -z "${DF_SHIMMY_DIR:-}" ] || args+=("-DDF_SHIMMY_DIR=$DF_SHIMMY_DIR")
    [ -z "${DF_SDL3_DIR:-}" ] || args+=("-DDF_SDL3_DIR=$DF_SDL3_DIR")
    cmake --preset "$preset" "${args[@]}"
    cmake --build --preset "$preset" --parallel "$n"
    ctest --preset "$preset" --output-on-failure --parallel "$n"
    if command -v ccache >/dev/null 2>&1; then ccache -s; fi
}

main() {
    if [ "$#" -gt 1 ]; then
        echo "usage: tools/ci/ci.sh [preset]" >&2
        return 2
    fi
    setup_ccache
    run_hygiene
    check_commits
    if [ "$#" -eq 1 ]; then run_preset "$1"; fi
    echo "Gate passed"
}

main "$@"
