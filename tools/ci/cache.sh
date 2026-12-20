#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Incremental format scan on the units changed since a base commit, then the parallel unit tests.
#   tools/ci/cache.sh <build-dir> [base]
# The scan runs in full when the base is missing or DF_FULL_SCAN=1 (release and nightly runs).
# Environment:
#   JOBS                      test width (default: all cores)
set -eu
JOBS=${JOBS:-$(nproc)}
build=${1:?usage: tools/ci/cache.sh <build-dir> [base]}
base=${2:-HEAD~1}
if [ "${DF_FULL_SCAN:-0}" = 1 ] || ! git rev-parse --verify --quiet "$base" >/dev/null; then
    changed=$(git ls-files -- code shim tools tests ':!packaging/native/codecs' | grep -E '\.(c|cc|cpp|cxx|h|hh|hpp)$' || true)
else
    changed=$(git diff --name-only --no-renames "$base" -- '*.c' '*.cpp' '*.h' | grep -v '^packaging/native/codecs/' || true)
fi
if [ -z "$changed" ]; then
    echo "cache: format scan skipped, no unit changed"
elif command -v clang-format >/dev/null 2>&1 && clang-format --version | grep -q ' 23\.'; then
    printf '%s\n' "$changed" | while IFS= read -r unit; do [ -f "$unit" ] && printf '%s\n' "$unit"; done \
        | xargs clang-format --dry-run -Werror
else
    echo "cache: format scan skipped, clang-format 23 is not installed"
fi
ctest --test-dir "$build" --output-on-failure --parallel "$JOBS"
