// SPDX-License-Identifier: GPL-3.0-or-later
// Stands in for the console: what a step writes to stderr goes to memory, so no file is made.
#pragma once
#include <array>
#include <cassert>
#include <cstdio>
#include <string>
#include <sys/mman.h>
#include <unistd.h>

namespace dfs::test {
/** Runs a step, gives what it wrote to stderr and shows it on stdout. */
template <class Step> std::string logged(Step &&step) {
    std::FILE *file = ::fdopen(::memfd_create("captured-log", MFD_CLOEXEC), "w+b");
    assert(file);
    assert(std::fflush(stderr) == 0);
    const int kept = ::dup(STDERR_FILENO);
    assert(kept >= 0 && ::dup2(::fileno(file), STDERR_FILENO) >= 0);
    step();
    assert(std::fflush(stderr) == 0);
    assert(::dup2(kept, STDERR_FILENO) >= 0);
    assert(::close(kept) == 0);
    assert(std::fseek(file, 0, SEEK_SET) == 0);
    std::array<char, 512> text{};
    const size_t size = std::fread(text.data(), 1, text.size() - 1, file);
    assert(std::fclose(file) == 0);
    std::printf("%s", text.data());
    assert(std::fflush(stdout) == 0); // a failed check after this must not lose the log
    return {text.data(), size};
}
} // namespace dfs::test
