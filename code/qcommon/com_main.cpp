// SPDX-License-Identifier: GPL-3.0-or-later
// The process entry: parse the launch, then run the boot callback on a big stack.
#include "com_public.h"
#include "sys/sys_report.h"
#include <cstdio>

namespace dfs {
namespace {
constexpr int kExitUsage = 2;
constexpr int kExitBootFailed = 1;
} // namespace

int run(int argc, char **argv, size_t stack_bytes, int (*boot)(const Launch &)) {
    const auto args =
        argc > 1 ? parse_command({argv + 1, static_cast<size_t>(argc - 1)}) : std::nullopt;
    if (!args) {
        dfs_write_text(stderr,
                       "usage: dutyfree2000 [--mod name] <program ELF> [syscalls.tsv] [disc image "
                       "or directory]\n");
        return kExitUsage;
    }
    try {
        return sys::run(stack_bytes, [&] { return boot(*args); });
    } catch (const std::exception &error) {
        dfs_write_text(stderr, "boot: %s\n", error.what());
        return kExitBootFailed;
    }
}
} // namespace dfs
