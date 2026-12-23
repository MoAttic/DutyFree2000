// SPDX-License-Identifier: GPL-3.0-or-later
#include "../native/install.h"
#include <cstdlib>
#include <shimmy/desktop.h>

#ifndef DF_SHIMMY_BUNDLE
extern "C" {
extern const char _binary_dutyfree2000_start[], _binary_dutyfree2000_end[];
}
#endif

void installer::install_runtime(const fs::path &stage, const fs::path &destination) {
    const auto binary = stage / "dutyfree2000";
#ifdef DF_SHIMMY_BUNDLE
    const char *bundled = std::getenv("SHIMMY_GAME_BIN");
    if (!bundled || !*bundled || !fs::is_regular_file(bundled)) {
        throw std::runtime_error("Missing bundled game binary. Re-download the installer.");
    }
    fs::copy_file(bundled, binary, fs::copy_options::overwrite_existing);
    std::ofstream(binary.parent_path() / "version.txt") << DF_INSTALLER_VERSION << '\n';
#else
    write_runtime(binary, _binary_dutyfree2000_start, _binary_dutyfree2000_end);
#endif
    fs::permissions(binary, fs::perms::owner_exec, fs::perm_options::add);

    ShimmyGameDescriptor game{};
    game.title = "DutyFree2000";
    auto path = stage / "DutyFree2000.desktop";
    auto exe = fs::absolute(destination / "dutyfree2000");
    fs::path icon;
#ifdef DF_GUI_INSTALLER
    icon = fs::absolute(destination.parent_path() / "dutyfree2000.png");
#endif
    char error[512]{};
    if (!shimmy_desktop_write_linux_desktop_entry(path.c_str(), &game, exe.c_str(), nullptr,
                                                  icon.c_str(), error, sizeof error)) {
        throw std::runtime_error(error);
    }
    fs::permissions(path, fs::perms::owner_exec, fs::perm_options::add);
}
