// SPDX-License-Identifier: GPL-3.0-or-later
// ci/gate.sh runs its cheap checks first. This reads the script and runs nothing.
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

int main(int argc, char **argv) {
    assert(argc == 2);
    std::ifstream in(std::filesystem::path(argv[1]) / "ci/gate.sh");
    const std::string gate{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    // The first failing step ends the script, so the order of this list is the order of refusal.
    assert(gate.find("\nset -euo pipefail\n") != std::string::npos);
    assert(gate.find("\nall=(lint guard changed sanitize llvm-debug default headless tidy "
                     "package)\n") != std::string::npos);
}
