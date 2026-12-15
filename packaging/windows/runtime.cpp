// SPDX-License-Identifier: GPL-3.0-or-later
#include "../native/install.h"

extern "C" {
extern const char _binary_dutyfree2000_exe_start[], _binary_dutyfree2000_exe_end[];
}

void installer::install_runtime(const fs::path &stage, const fs::path &) {
    write_runtime(stage / "dutyfree2000.exe", _binary_dutyfree2000_exe_start, _binary_dutyfree2000_exe_end);
}
