// SPDX-License-Identifier: GPL-3.0-or-later
#include "com_public.h"

namespace dfs {
std::optional<Launch> parse_command(std::span<char *const> args) {
    Launch launch{};
    for (size_t i = 0; i < args.size(); ++i) {
        const char *arg = args[i];
        if (!arg || !*arg)
            return {};
        if (std::string_view(arg) == "--mod") {
            if (launch.mod || ++i == args.size() || !args[i] || !valid_mod_name(args[i]))
                return {};
            launch.mod = args[i];
        } else if (std::string_view(arg).starts_with("--"))
            return {};
        else if (!launch.elf)
            launch.elf = arg;
        else if (!launch.names)
            launch.names = arg;
        else if (!launch.disc)
            launch.disc = arg;
        else
            return {};
    }
    if (!launch.elf)
        return {};
    return launch;
}
} // namespace dfs
