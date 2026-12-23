#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Check clang-format on tracked C and C++ files under code, shim, tools, tests and packaging.
# The vendored third party codecs are excluded. Uses the repository .clang-format.
#   ci/format.sh          check only, fail on any drift
#   ci/format.sh --fix    rewrite drifting files in place
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$ROOT"

mapfile -t files < <(git -c safe.directory="$ROOT" ls-files -- code shim tools tests packaging \
    ':!packaging/native/codecs' | grep -E '\.(c|cc|cpp|cxx|h|hh|hpp)$')

if [ "${1:-}" = "--fix" ]; then
    clang-format -i "${files[@]}"
else
    clang-format --dry-run -Werror "${files[@]}"
fi
echo "Format passed (${#files[@]} files)"
