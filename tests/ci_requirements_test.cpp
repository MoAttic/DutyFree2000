// SPDX-License-Identifier: GPL-3.0-or-later
// The committed list of what CI installs names the tools a build of this repository starts with.
#include "committed_files.h"
#include "dfs_check.h"
#include <string>

int main() {
    test_begin();
    for (const char *tool : {"cmake", "ninja", "gcc", "g++"}) {
        const std::string line = std::string("\nbuild tool ") + tool + "\n";
        CHECK(dfs::test::kRequirements.find(line) != std::string_view::npos);
    }
    return test_finish();
}
