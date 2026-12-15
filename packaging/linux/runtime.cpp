// SPDX-License-Identifier: GPL-3.0-or-later
#include "../native/install.h"

extern "C" {
extern const char _binary_dutyfree2000_start[], _binary_dutyfree2000_end[];
}

void installer::install_runtime(const fs::path &stage, const fs::path &destination) {
    const auto binary = stage / "dutyfree2000";
    write_runtime(binary, _binary_dutyfree2000_start, _binary_dutyfree2000_end);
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
    for (char ch : fs::absolute(destination.parent_path() / "dutyfree2000-title.png").string()) {
        if (ch == '\\') desktop << '\\';
        desktop << ch;
    }
    desktop << '\n';
#endif
    desktop.close();
    fs::permissions(path, fs::perms::owner_exec, fs::perm_options::add);
}
