#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The Tiny target: the game for 64-bit ARM Linux that draws on the processor alone. This cross builds it, checks
# that it is an ARM program which needs no graphics driver, starts it under an emulator and runs the benchmark there
# under the memory limit of the target. The rate an emulator reaches says nothing about a board.
#   ci/tiny.sh
# Optional environment, beside that of ci/ci.sh:
#   DF_ARM64_SYSROOT   folder with the unpacked arm64 packages, when the host has none installed
#   QEMU_AARCH64       the emulator (default: qemu-aarch64)
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$ROOT"
export JOBS=${JOBS:-$(nproc)}
preset=linux-arm64-tiny-release
tree=.scratch/$preset
host=.scratch/tiny-host
headers=.scratch/tiny-headers
sysroot=${DF_ARM64_SYSROOT:-}
emulator=(env QEMU_LD_PREFIX="${sysroot:-/}" "${QEMU_AARCH64:-qemu-aarch64}")
memory_kib=$((256 * 1024))

args=()
if [ -z "${CMAKE_C_COMPILER_LAUNCHER:-}" ] && command -v ccache >/dev/null 2>&1; then
    args+=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
fi
[ -z "${DF_MOTECH_DIR:-}" ] || args+=("-DMOTECH_SOURCE_DIR=$DF_MOTECH_DIR")

# The promoter runs on this machine, and the headers without a library are the same for every processor.
cmake -S . -B "$host" -G Ninja -DDF_BUILD_PROMOTER=ON "-DFETCHCONTENT_BASE_DIR=$ROOT/.scratch/deps" "${args[@]}"
cmake --build "$host" --target df_check_promoted --parallel "$JOBS"
mkdir -p "$headers"
cp -r /usr/include/nlohmann /usr/include/simde "$headers/"

[ -z "${DF_SHIMMY_DIR:-}" ] || args+=("-DDF_SHIMMY_DIR=$DF_SHIMMY_DIR")
[ -z "${DF_SDL3_DIR:-}" ] || args+=("-DDF_SDL3_DIR=$DF_SDL3_DIR")
[ -z "${DF_JOLT_DIR:-}" ] || args+=("-DFETCHCONTENT_SOURCE_DIR_JOLTPHYSICS=$DF_JOLT_DIR")
[ -z "${DF_OZZ_DIR:-}" ] || args+=("-DFETCHCONTENT_SOURCE_DIR_OZZ=$DF_OZZ_DIR")
[ -z "${DF_OGG_DIR:-}" ] || args+=("-DFETCHCONTENT_SOURCE_DIR_OGG=$DF_OGG_DIR")
[ -z "${DF_VORBIS_DIR:-}" ] || args+=("-DFETCHCONTENT_SOURCE_DIR_VORBIS=$DF_VORBIS_DIR")
cmake --preset "$preset" "-DDF_ARM64_SYSROOT=$sysroot" "-DDF_HEADERS=$ROOT/$headers" \
    "-DDF_PROMOTER=$ROOT/$host/df_check_promoted" "${args[@]}"
cmake --build --preset "$preset" --parallel "$JOBS"

for program in dutyfree2000 df_tiny_bench; do
    readelf -h "$tree/$program" | grep -q 'Machine:[[:space:]]*AArch64' ||
        { echo "ci/tiny.sh: $program is no ARM program" >&2; exit 1; }
    needed=$(readelf -d "$tree/$program" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p')
    if grep -E '^lib(GL|EGL|vulkan|gbm|drm)' <<<"$needed"; then
        echo "ci/tiny.sh: $program needs a graphics driver" >&2
        exit 1
    fi
done
# SDL opens a graphics library by its name, so the name must not be there either.
if grep -a -o -m 1 -E 'lib(GLESv2|EGL|GL|vulkan)\.so[.0-9]*' "$tree/dutyfree2000"; then
    echo "ci/tiny.sh: dutyfree2000 can open a graphics driver" >&2
    exit 1
fi

# A start without the data of the game ends with the words that ask for it.
home=$(mktemp -d)
trap 'rm -rf "$home"' EXIT
said=$(HOME=$home XDG_DATA_HOME=$home "${emulator[@]}" "$tree/dutyfree2000" --no-dialog 2>&1 || true)
printf '%s\n' "$said"
grep -q 'DutyFree2000' <<<"$said" || { echo "ci/tiny.sh: dutyfree2000 does not start" >&2; exit 1; }

# A few frames reach the peak of the memory, and an emulator takes seconds for each.
report=$("${emulator[@]}" "$tree/df_tiny_bench" --frames 8 --warm 2)
printf '%s\n' "$report"
peak=$(sed -n 's/.*peak_ram_mib=\([0-9]*\).*/\1/p' <<<"$report")
[ -n "$peak" ] && [ $((peak * 1024)) -lt "$memory_kib" ] ||
    { echo "ci/tiny.sh: the benchmark holds ${peak:-an unknown number of} MiB, the target has 256" >&2; exit 1; }
echo "Tiny target passed"
