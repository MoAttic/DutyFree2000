// SPDX-License-Identifier: GPL-3.0-or-later
#include "setup.h"
#include <iostream>

int main(int argc, char **argv) {
#ifdef DF_GUI_INSTALLER
    auto name = installer::fs::path(argv[0]).filename();
    if (name == "Uninstall.exe" || name == "uninstall-dutyfree2000") {
        char flag[] = "--uninstall";
        std::vector<char *> args(argv, argv + argc);
        args.insert(args.begin() + 1, flag);
        args.push_back(nullptr);
        return installer::run_setup(argc + 1, args.data());
    }
    if (argc != 3 || argv[1][0] == '-') {
        return installer::run_setup(argc, argv);
    }
#endif
    if (argc != 3) {
        return 2;
    }
    try {
        auto version = installer::install(argv[1], argv[2]);
#ifdef DF_GUI_INSTALLER
        installer::write_icon(argv[2]);
        installer::write_bundled_files(argv[2]);
#endif
        std::cout << version << '\n';
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
