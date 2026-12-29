#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The joined gate in one tree. The cheap checks come first, so a change they refuse ends before a long build or
# test: the repository lint, the MoTech guard and clang-tidy on the files that differ from main. Then sanitize,
# the thread sanitizer, GCC, headless, the full tidy on Clang, the 100 ms CPU time gate and the Linux package. ci/ci.sh says which tests each preset runs.
#   ci/gate.sh             every step
#   ci/gate.sh <step>...   the named steps: lint, guard, changed, sanitize, tsan, default, headless, tidy,
#                          duration, package
# Each step is ci/ci.sh or packaging/build.cmake. A preset's build tree is deleted as soon as its tests pass. The
# guard and changed steps leave the headless and tidy trees, which those presets build on. The first failure
# stops the gate and keeps its tree. The environment of ci/ci.sh applies. The package is left in .scratch/dist.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$ROOT"
JOBS=${JOBS:-$(nproc)}
export JOBS

# The user and system seconds of every process this shell has waited for. The builtin runs in this
# shell, since a subshell would count its own children only.
processor_seconds() {
    times >.scratch/gate-times
    cpu=$(awk -F'[ms ]+' 'NR == 2 { printf "%d", $1 * 60 + $2 + $3 * 60 + $4 }' .scratch/gate-times)
}

# Run one step between two lines that carry the UTC clock time, the second with the seconds it took
# and the processor seconds it used.
step() {
    local name=$1 began=$SECONDS cpu cpu_began
    shift
    processor_seconds
    cpu_began=$cpu
    echo "gate step $name start $(date -u +%H:%M:%SZ)"
    "$@"
    processor_seconds
    echo "gate step $name end $(date -u +%H:%M:%SZ) $((SECONDS - began)) s $((cpu - cpu_began)) cpu s"
}
mkdir -p .scratch

package_linux() {
    local args=() name variable
    for name in SHIMMY SDL3 MOTECH JOLT OZZ; do
        variable=DF_${name}_DIR
        [ -z "${!variable:-}" ] || args+=("-D$variable=${!variable}")
    done
    cmake "-DDF_ROOT=$ROOT" -DDF_PLATFORM=linux -DDF_VERSION=0.0.0 "-DDF_JOBS=$JOBS" \
        "-DDF_OUTPUT=$ROOT/.scratch/dist/DutyFree2000-0.0.0-linux-x86_64-installer.run" \
        "-DDF_PORTABLE_DIR=$ROOT/.scratch/dist" "-DDF_WORK_DIR=$ROOT/.scratch/pkg-linux" \
        "-DDF_DEPS_DIR=$ROOT/.scratch/deps" ${args[@]+"${args[@]}"} -P packaging/build.cmake
}

all=(lint guard changed sanitize tsan default headless tidy duration package)
[ "$#" -gt 0 ] || set -- "${all[@]}"
# A wrong name stops the gate before any step has run.
for name in "$@"; do
    case $name in
    lint | guard | changed | sanitize | tsan | default | headless | tidy | duration | package) ;;
    *)
        echo "ci/gate.sh: unknown step '$name'. Steps: ${all[*]}" >&2
        exit 2
        ;;
    esac
done

for preset in "$@"; do
    case $preset in
    package) step package package_linux ;;
    lint) step lint ci/ci.sh ;;
    guard | changed) step "$preset" ci/ci.sh "$preset" ;;
    duration)
        step duration ci/ci.sh duration
        rm -rf .scratch/release
        ;;
    *)
        step "$preset" ci/ci.sh "$preset"
        rm -rf ".scratch/$preset"
        ;;
    esac
done
if [ "$*" = "${all[*]}" ]; then
    echo "Joined gate passed"
else
    echo "Gate steps passed: $*"
fi
