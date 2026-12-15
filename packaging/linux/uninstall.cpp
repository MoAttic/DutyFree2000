// SPDX-License-Identifier: GPL-3.0-or-later
#include "../native/editions.h"
#include "../native/uninstall.h"
#include "zenity.h"
#include "launchers.h"
#include <cstdlib>
#include <iostream>

namespace fs = std::filesystem;

int main(int argc, char **argv) {
    bool yes = false, purge = false;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--yes") yes = true;
        else if (arg == "--purge-saves") purge = true;
        else {
            std::cerr << "Usage: uninstall-dutyfree2000 [--yes] [--purge-saves]\n";
            return arg == "--help" ? 0 : 2;
        }
    }
    if (!yes) {
        std::string choice;
        int status = run_zenity({"--list", "--checklist", "--title=Uninstall DutyFree2000",
            "--text=Remove DutyFree2000 and all extracted editions?", "--ok-label=Uninstall",
            "--column=Delete", "--column=Optional data", "--column=Value", "--hide-column=3",
            "--print-column=3", purge ? "TRUE" : "FALSE", "Save files and settings", "purge"}, &choice);
        if (status == 1) return 0;
        if (status != 0 || (!choice.empty() && choice != "purge")) {
            std::cerr << "Cannot open Zenity. Run with --yes to uninstall without a dialog.\n";
            return 1;
        }
        purge = choice == "purge";
    }
    try {
        auto exe = fs::canonical("/proc/self/exe");
        auto root = exe.parent_path();
        if (purge) {
            const char *xdg = std::getenv("XDG_DATA_HOME"), *home = std::getenv("HOME");
            fs::path data;
            if (xdg && *xdg) data = xdg;
            else if (home && *home) data = fs::path(home) / ".local/share";
            if (!data.is_absolute()) throw std::runtime_error("Set an absolute XDG_DATA_HOME.");
            // SDL_GetPrefPath in sys_video.cpp owns the profile outside the install tree.
            auto profile = data / "TimeSplitters" / "Recomp";
            if (installer::directory(profile)) {
                fs::remove(profile / "settings.json");
                installer::remove_empty(profile);
            }
        }
        if (std::getenv("XDG_DATA_HOME") || std::getenv("HOME"))
            for (const auto &edition : installer::versions) launcher::update(root / edition.key, false, false);
        installer::remove_install(root, installer::versions, purge);
        fs::remove(exe);
        installer::remove_empty(root);
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "Uninstall failed: " << e.what() << '\n';
        if (!yes) run_zenity({"--error", "--no-markup", "--text=Uninstall failed. Check file permissions and retry."});
        return 1;
    }
}
