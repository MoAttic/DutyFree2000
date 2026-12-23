// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_diagnostics.h"
#include <cstdlib>
#include <optional>
#include <stdexcept>

namespace dfs::sys {
namespace {
std::optional<Diagnostics> g_diagnostics;
} // namespace

const Diagnostics &diagnostics() {
    if (!g_diagnostics) {
        throw std::logic_error("Diagnostics read before the options loaded");
    }
    return *g_diagnostics;
}

void set_diagnostics(Diagnostics value) {
    if (g_diagnostics) {
        throw std::logic_error("Diagnostics were already installed");
    }
    g_diagnostics = std::move(value);
}

const char *host_env(const char *name) {
    return std::getenv(name);
}

#ifdef _WIN32
const wchar_t *host_env_wide(const wchar_t *name) {
    return _wgetenv(name);
}
#endif
} // namespace dfs::sys
