// SPDX-License-Identifier: GPL-3.0-or-later
// A fake of the diagnostics seam for unit tests. It never touches the disk or the environment.
#pragma once
#include "sys/sys_diagnostics.h"

namespace dfs::sys {
/** The diagnostics a unit test runs under, writable so one process can try both settings. */
Diagnostics &fake_diagnostics();
} // namespace dfs::sys
