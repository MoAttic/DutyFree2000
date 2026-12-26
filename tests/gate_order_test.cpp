// SPDX-License-Identifier: GPL-3.0-or-later
// ci/gate.sh runs its cheap checks first. The real script runs over a faked ci/ci.sh and cmake that
// write down each call, so a faked finding shows what had run when the gate stopped.
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace fs = std::filesystem;

namespace {

void write(const fs::path &path, const std::string &text) {
    std::ofstream(path) << text;
    fs::permissions(path, fs::perms::owner_all);
}

std::string read(const fs::path &path) {
    std::ifstream in(path);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// Runs the gate where the named ci/ci.sh call ends with a finding, and answers every call made.
std::string calls(const fs::path &tree, const std::string &finding, bool passes) {
    fs::remove(tree / "calls");
    write(tree / "finding", finding);
    const std::string command = "cd '" + tree.string() +
                                "' && PATH=\"$PWD/bin:$PATH\" JOBS=1 bash " +
                                "ci/gate.sh >out 2>&1";
    assert((std::system(command.c_str()) == 0) == passes);
    return read(tree / "calls");
}

} // namespace

int main(int argc, char **argv) {
    assert(argc == 3);
    const fs::path tree = fs::path(argv[2]) / "gate_order";
    fs::remove_all(tree);
    fs::create_directories(tree / "ci");
    fs::create_directories(tree / "bin");
    fs::copy_file(fs::path(argv[1]) / "ci/gate.sh", tree / "ci/gate.sh");
    write(tree / "ci/ci.sh", "#!/bin/sh\n"
                             "echo \"${1:-lint}\" >>calls\n"
                             "[ \"${1:-lint}\" != \"$(cat finding)\" ]\n");
    write(tree / "bin/cmake", "#!/bin/sh\necho package >>calls\n");

    assert(calls(tree, "lint", false) == "lint\n");
    assert(calls(tree, "guard", false) == "lint\nguard\n");
    assert(calls(tree, "changed", false) == "lint\nguard\nchanged\n");
    assert(calls(tree, "none", true) == "lint\nguard\nchanged\nsanitize\nllvm-debug\ndefault\n"
                                        "headless\ntidy\npackage\n");
    fs::remove_all(tree);
}
