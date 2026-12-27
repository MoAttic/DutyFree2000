#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# ci/deps.sh reads ci/requirements.txt before it installs anything. apt-get is a fake here, so nothing is installed.
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/ci" "$work/bin"
cp "$root/ci/deps.sh" "$work/ci/deps.sh"
printf '#!/bin/sh\necho "$*" >> "%s/asked"\n' "$work" > "$work/bin/apt-get"
chmod +x "$work/bin/apt-get"

fail() {
    echo "ci/deps_test.sh: $1" >&2
    exit 1
}

# Run the build role over a list of one apt line and the given line.
build() {
    printf 'build apt g++\n%s\n' "$1" > "$work/ci/requirements.txt"
    rm -f "$work/asked"
    PATH="$work/bin:$PATH" sh "$work/ci/deps.sh" build 2> "$work/said"
}

build 'build tool ninja' || fail "a tool line was refused"
grep -qx 'install -y --no-install-recommends g++' "$work/asked" || fail "a tool line changed what is installed"

if build 'build tool Ninja/1'; then fail "a bad tool name passed"; fi
grep -q 'line 2: bad tool name' "$work/said" || fail "a bad tool name was not named"
[ ! -e "$work/asked" ] || fail "a bad line installed packages"

# The tools a build of this repository starts with.
for tool in cmake ninja gcc g++; do
    grep -qxF "build tool $tool" "$root/ci/requirements.txt" || fail "no build tool $tool"
done
