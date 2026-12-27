// SPDX-License-Identifier: GPL-3.0-or-later
// ci/gate.sh runs its cheap checks first. This holds the script as committed and runs nothing.
#include "committed_release.h"
#include <cassert>
#include <string>

int main() {
    const std::string gate = dfs::test::committed("ci/gate.sh");
    // The first failing step ends the script, so the order of this list is the order of refusal.
    assert(gate.find("\nset -euo pipefail\n") != std::string::npos);
    assert(
        gate.find("\nall=(lint guard changed sanitize default headless tidy duration package)\n") !=
        std::string::npos);
}
