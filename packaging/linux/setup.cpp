// SPDX-License-Identifier: GPL-3.0-or-later
#include "../native/setup.h"
#include "launchers.h"
#include <iostream>

using namespace installer;

#ifdef DF_GUI_INSTALLER
void installer::register_game(const fs::path &) {}

void installer::shortcuts(const fs::path &dir, bool menu, bool desktop) {
    launcher::update(dir, menu, desktop);
}
#endif

int main(int argc, char **argv) {
#ifdef DF_GUI_INSTALLER
    if (argc == 1) return run_setup();
#endif
    if (argc != 3) return 2;
    try {
        auto version = install(argv[1], argv[2]);
#ifdef DF_GUI_INSTALLER
        write_icon(argv[2]);
        write_bundled_files(argv[2]);
#endif
        std::cout << version << '\n';
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
