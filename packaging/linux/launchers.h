// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdlib>
#include <filesystem>
#include <stdexcept>

namespace launcher {
namespace fs = std::filesystem;

inline fs::path data_home() {
    const char *xdg = std::getenv("XDG_DATA_HOME"), *home = std::getenv("HOME");
    if (xdg && *xdg) return xdg;
    if (home && *home) return fs::path(home) / ".local/share";
    throw std::runtime_error("User folder unavailable. Set HOME or XDG_DATA_HOME.");
}

inline void update(const fs::path &directory, bool menu, bool desktop) {
    auto entry = directory / "DutyFree2000.desktop";
    auto link = [&](const fs::path &folder, bool enabled) {
        auto file = folder / ("DutyFree2000-" + directory.filename().string() + ".desktop");
        if (fs::is_symlink(file) && fs::read_symlink(file) == entry) {
            if (!enabled) fs::remove(file);
        } else if (enabled) {
            fs::create_directories(folder);
            fs::create_symlink(entry, file);
        }
    };
    link(data_home() / "applications", menu);
    if (auto home = std::getenv("HOME"); home && *home) link(fs::path(home) / "Desktop", desktop);
    else if (desktop) throw std::runtime_error("Desktop unavailable. Set HOME.");
}
} // namespace launcher
