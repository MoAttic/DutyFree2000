// SPDX-License-Identifier: GPL-3.0-or-later
#include "../native/install.h"
#include <cstdlib>

#ifndef DF_SHIMMY_BUNDLE
extern "C" {
extern const char _binary_dutyfree2000_start[], _binary_dutyfree2000_end[];
}
#endif

void installer::install_runtime(const fs::path &stage, const fs::path &destination) {
    const auto binary = stage / "dutyfree2000";
#ifdef DF_SHIMMY_BUNDLE
    const char *bundled = std::getenv("SHIMMY_GAME_BIN");
    if (!bundled || !*bundled || !fs::is_regular_file(bundled))
        throw std::runtime_error("Missing bundled game binary. Re-download the installer.");
    fs::copy_file(bundled, binary, fs::copy_options::overwrite_existing);
    const auto x11_plugin = fs::path(bundled).parent_path().parent_path() / "installer/shimmy_backend_x11.so";
    if (fs::is_regular_file(x11_plugin))
        fs::copy_file(x11_plugin, stage / "shimmy_backend_x11.so", fs::copy_options::overwrite_existing);
    std::ofstream(binary.parent_path() / "version.txt") << DF_INSTALLER_VERSION << '\n';
#else
    write_runtime(binary, _binary_dutyfree2000_start, _binary_dutyfree2000_end);
#endif
    fs::permissions(binary, fs::perms::owner_exec, fs::perm_options::add);

    // Desktop entries unescape string values before interpreting Exec quoting.
    std::string command;
    for (char ch : fs::absolute(destination / "dutyfree2000").string()) {
        if (ch == '\n' || ch == '\r') throw std::runtime_error("Invalid launcher path. Select another folder.");
        if (ch == '%') command += '%';
        if (ch == '"' || ch == '$' || ch == '`' || ch == '\\') command += "\\\\";
        if (ch == '\\') command += '\\';
        command += ch;
    }
    auto path = stage / "DutyFree2000.desktop";
    auto desktop = output(path);
    desktop << "[Desktop Entry]\nType=Application\nName=DutyFree2000\nTerminal=false\nExec=\""
            << command << "\"\n";
#ifdef DF_GUI_INSTALLER
    desktop << "Icon=";
    for (char ch : fs::absolute(destination.parent_path() / "dutyfree2000.png").string()) {
        if (ch == '\\') desktop << '\\';
        desktop << ch;
    }
    desktop << '\n';
#endif
    desktop.close();
    fs::permissions(path, fs::perms::owner_exec, fs::perm_options::add);
}
