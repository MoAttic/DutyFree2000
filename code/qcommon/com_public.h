// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "com_mod.h"
#include "com_sha256.h"
#include "sys/sys_public.h"
#include <optional>
#include <span>

namespace dfs {
/** A named integer setting with a range and a step. It binds existing settings storage. */
struct Cvar {
    std::string_view name;
    int min, max, step;
    /** True when a value lies in the range on a step from the minimum. */
    bool accepts(int candidate) const;
    /** Stores a value when it is accepted. False leaves the target alone. */
    bool set(int &value, int candidate) const;
};
/** The launch arguments: the program ELF, the syscall names, the disc and the optional mod. */
struct Launch {
    const char *elf, *names, *disc;
    const char *mod = nullptr;
};
/** Parses the launch arguments, which never include the program name. Empty when they are bad. */
std::optional<Launch> parse_command(std::span<char *const> args);
/** Parses the command line and runs boot on a stack of the given size. Returns the exit status. */
int run(int argc, char **argv, size_t stack_bytes, int (*boot)(const Launch &));

/** Reads and writes the small files of one directory by plain leaf name. */
class Files {
    std::filesystem::path root;

  public:
    /** Opens the store on a directory. */
    explicit Files(std::filesystem::path dir) : root(std::move(dir)) {}
    /** Reads a file of the directory. A name with a directory part is an error. */
    sys::Read load(const std::filesystem::path &name, std::string &out) const;
    /** Writes a file of the directory atomically. False for a bad name or a failed write. */
    bool save(const std::filesystem::path &name, std::string_view bytes) const;
};
/** The guest nanoseconds that a count of checkpoints, calls and instruction pairs stands for. */
uint64_t work_ns(uint64_t checkpoints, uint64_t calls, uint64_t pairs);
} // namespace dfs
