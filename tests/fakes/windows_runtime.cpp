// SPDX-License-Identifier: GPL-3.0-or-later
// The Windows install step under its own name. Both runtimes define the one step, and
// native_setup_test links the two.
#define install_runtime install_windows_runtime
#include "../../packaging/windows/runtime.cpp"
