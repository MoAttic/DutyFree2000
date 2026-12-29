// SPDX-License-Identifier: GPL-3.0-or-later
// ci/gate.sh runs its cheap checks first, and ci/ci.sh leaves a configured ccache alone. This holds
// the scripts as committed and runs nothing.
#include "committed_release.h"
#include <cassert>
#include <string>

int main() {
    const std::string gate = dfs::test::committed("ci/gate.sh");
    // The first failing step ends the script, so the order of this list is the order of refusal.
    assert(gate.find("\nset -euo pipefail\n") != std::string::npos);
    assert(
        gate.find(
            "\nall=(lint guard changed sanitize tsan default headless tidy duration package)\n") !=
        std::string::npos);

    // The cache folder, size and compiler check are set only when no ccache configuration names a
    // folder.
    const std::string ci = dfs::test::committed("ci/ci.sh");
    const auto probe = ci.find("if grep -q '^(default) cache_dir ' <<<\"$config\"; then\n");
    assert(probe != std::string::npos);
    const auto end = ci.find("\n        fi\n", probe);
    assert(end != std::string::npos);
    for (const char *name :
         {"export CCACHE_DIR=", "export CCACHE_MAXSIZE=", "export CCACHE_COMPILERCHECK="}) {
        const auto set = ci.find(name);
        assert(set > probe && set < end && ci.find(name, set + 1) == std::string::npos);
    }
}
