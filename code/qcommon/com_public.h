// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "com_mod.h"
#include "com_sha256.h"
#include "sys/sys_public.h"
#include <optional>
#include <span>

namespace dfs {
// A cvar binds existing settings storage. There is no process-wide registry.
struct Cvar {
    std::string_view name;
    int min, max, step;
    bool accepts(int candidate) const;
    bool set(int &value, int candidate) const;
};
struct Launch {
    const char *elf, *names, *disc;
    const char *mod = nullptr;
};
std::optional<Launch> parse_command(std::span<char *const> args);
int run(int argc, char **argv, size_t stack_bytes, int (*boot)(const Launch &));

class Files {
    std::filesystem::path root;

  public:
    explicit Files(std::filesystem::path dir) : root(std::move(dir)) {}
    sys::Read load(const std::filesystem::path &name, std::string &out) const;
    bool save(const std::filesystem::path &name, std::string_view bytes) const;
};
uint64_t work_ns(uint64_t checkpoints, uint64_t calls, uint64_t pairs);
} // namespace dfs
