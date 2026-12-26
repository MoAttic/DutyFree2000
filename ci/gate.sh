#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The joined gate in one tree: sanitize, Clang, GCC, headless with the MoTech guard, tidy and the Linux package.
#   ci/gate.sh
# Each step is ci/ci.sh or packaging/build.cmake. A preset's build tree is deleted as soon as its tests pass,
# so only one tree stands at a time beside the shared dependency sources in .scratch/deps. The first failure
# stops the gate and keeps its tree. The environment of ci/ci.sh applies. The package is left in .scratch/dist.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$ROOT"
JOBS=${JOBS:-$(nproc)}
export JOBS

# llvm-debug is the Clang build and default is the GCC build.
for preset in sanitize llvm-debug default headless tidy; do
    ci/ci.sh "$preset"
    # The guard builds in the headless tree, so it runs before that tree goes.
    [ "$preset" != headless ] || ci/ci.sh guard
    rm -rf ".scratch/$preset"
done

args=()
for name in SHIMMY SDL3 MOTECH JOLT OZZ; do
    variable=DF_${name}_DIR
    [ -z "${!variable:-}" ] || args+=("-D$variable=${!variable}")
done
cmake "-DDF_ROOT=$ROOT" -DDF_PLATFORM=linux -DDF_VERSION=0.0.0 "-DDF_JOBS=$JOBS" \
    "-DDF_OUTPUT=$ROOT/.scratch/dist/DutyFree2000-0.0.0-linux-x86_64-installer.run" \
    "-DDF_PORTABLE_DIR=$ROOT/.scratch/dist" "-DDF_WORK_DIR=$ROOT/.scratch/pkg-linux" \
    "-DDF_DEPS_DIR=$ROOT/.scratch/deps" ${args[@]+"${args[@]}"} -P packaging/build.cmake
echo "Joined gate passed"
