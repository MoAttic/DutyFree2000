// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "com_engine.h"
#include "com_mod.h"
extern "C" {
#include "com_sha256.h"
}
#include "sys/sys_public.h"
#include <optional>
#include <span>
#include <string>

namespace dfs {
/** The launch arguments: the program ELF, the syscall names, the disc and the mod. An argument that
 *  was not given is empty. */
struct Launch {
    std::string elf, names, disc, mod;
};
/** Parses the launch arguments, which never include the program name. Empty when they are bad. */
std::optional<Launch> parse_command(std::span<char *const> args);
/** Parses the command line and runs boot on a stack of the given size. Returns the exit status. */
int run(int argc, char **argv, size_t stack_bytes, int (*boot)(const Launch &));
} // namespace dfs
