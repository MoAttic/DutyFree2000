// SPDX-License-Identifier: GPL-3.0-or-later
// The launch arguments: the program ELF, the syscall names, the disc and the optional mod.
#include "com_public.h"

namespace dfs {
namespace {
/** Reads the value of a --mod flag at index i, advancing i past it. False when it is invalid. */
bool take_mod(Launch &launch, std::span<char *const> args, size_t &i) {
    if (launch.mod != nullptr) {
        return false;
    }
    ++i;
    if (i == args.size() || args[i] == nullptr || !valid_mod_name(args[i])) {
        return false;
    }
    launch.mod = args[i];
    return true;
}

/** Stores a positional argument in the next free slot: ELF, then names, then disc. */
bool take_positional(Launch &launch, const char *arg) {
    for (const char **slot : {&launch.elf, &launch.names, &launch.disc}) {
        if (*slot == nullptr) {
            *slot = arg;
            return true;
        }
    }
    return false;
}
} // namespace

std::optional<Launch> parse_command(std::span<char *const> args) {
    Launch launch{};
    for (size_t i = 0; i < args.size(); ++i) {
        const char *arg = args[i];
        if (arg == nullptr || *arg == '\0') {
            return {};
        }
        const std::string_view text(arg);
        const bool taken = text == "--mod"          ? take_mod(launch, args, i)
                           : text.starts_with("--") ? false
                                                    : take_positional(launch, arg);
        if (!taken) {
            return {};
        }
    }
    if (launch.elf == nullptr) {
        return {};
    }
    return launch;
}
} // namespace dfs
