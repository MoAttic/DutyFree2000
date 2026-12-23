// SPDX-License-Identifier: GPL-3.0-or-later
// Stands in for sys_diagnostics.cpp in unit tests. The test executable defines every symbol of the
// seam, so the linker never pulls the real object from the library. Unit tests run headless, as
// the real binary does when the diagnostics ask for it. Host facts still come from the process
// environment, which the tests that move the home folders set themselves.
#include "fake_diagnostics.h"
#include <cstdlib>
#include <utility>

namespace dfs::sys {
namespace {
Diagnostics unit_defaults() {
    Diagnostics value;
    value.headless = true;
    return value;
}

Diagnostics g_unit_settings = unit_defaults();
} // namespace

Diagnostics &fake_diagnostics() {
    return g_unit_settings;
}

const Diagnostics &diagnostics() {
    return g_unit_settings;
}

void set_diagnostics(Diagnostics value) {
    g_unit_settings = std::move(value);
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
