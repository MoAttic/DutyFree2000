// SPDX-License-Identifier: GPL-3.0-or-later
#include "../native/install.h"
#include <cstdlib>
extern "C" {
#include <shimmy/desktop.h>
}

#ifndef DF_SHIMMY_BUNDLE
extern "C" {
extern const char _binary_dutyfree2000_start[], _binary_dutyfree2000_end[];
}
#endif

void installer::install_runtime(const fs::path &root) {
    const auto binary = root / "dutyfree2000";
#ifdef DF_SHIMMY_BUNDLE
    const char *bundled = std::getenv("SHIMMY_GAME_BIN");
    if (!bundled || !*bundled || !df::host::is_file(bundled)) {
        throw std::runtime_error("Missing bundled game binary. Re-download the installer.");
    }
    df::host::copy_file(bundled, binary);
    *installer::output(binary.parent_path() / "version.txt") << DF_INSTALLER_VERSION << '\n';
#else
    write_runtime(binary, _binary_dutyfree2000_start, _binary_dutyfree2000_end);
#endif
    df::host::add_owner_exec(binary);

    ShimmyGameDescriptor game{};
    game.title = "DutyFree2000";
    auto path = root / "DutyFree2000.desktop";
    auto exe = fs::absolute(binary);
    // The setup window saves the game icon here.
    auto icon = fs::absolute(root / "dutyfree2000.png");
    char error[512]{};
    if (!shimmy_desktop_write_linux_desktop_entry(path.c_str(), &game, exe.c_str(), nullptr,
                                                  icon.c_str(), error, sizeof error)) {
        throw std::runtime_error(error);
    }
    df::host::add_owner_exec(path);
}
