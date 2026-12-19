// SPDX-License-Identifier: GPL-3.0-or-later
#include "com_public.h"
#include <cstdio>

namespace dfs {
int run(int argc, char **argv, size_t stack_bytes, int (*boot)(const Launch &)) {
    auto args = argc > 1 ? parse_command({argv + 1, static_cast<size_t>(argc - 1)}) : std::nullopt;
    if (!args) {
        std::fputs("usage: dutyfree2000 [--mod name] <program ELF> [syscalls.tsv] [disc image or "
                   "directory]\n",
                   stderr);
        return 2;
    }
    try {
        return sys::run(stack_bytes, [&] { return boot(*args); });
    } catch (const std::exception &error) {
        std::fprintf(stderr, "boot: %s\n", error.what());
        return 1;
    }
}
} // namespace dfs
