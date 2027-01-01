// SPDX-License-Identifier: GPL-3.0-or-later
// The setup program of Windows and Linux. It installs the game. The game takes in its own disc data
// at its first run.
#pragma once
#include "editions.h"
#include "install.h"
#include "uninstall.h"
#include <cstdio>
extern "C" {
#include <shimmy/shimmy.h>
}
#include <string>
#include <string_view>
#include <vector>

// The assembler names are spelled out because 32 bit Windows adds an underscore to a C name, and
// objcopy defines these without it.
extern "C" {
extern const uint8_t
    _binary_dutyfree2000_title_png_start[] asm("_binary_dutyfree2000_title_png_start");
extern const uint8_t _binary_dutyfree2000_title_png_end[] asm("_binary_dutyfree2000_title_png_end");
extern const uint8_t _binary_installer_png_start[] asm("_binary_installer_png_start");
extern const uint8_t _binary_installer_png_end[] asm("_binary_installer_png_end");
extern const uint8_t _binary_game_png_start[] asm("_binary_game_png_start");
extern const uint8_t _binary_game_png_end[] asm("_binary_game_png_end");
}

namespace installer {
inline size_t bytes(const uint8_t *first, const uint8_t *last) {
    return reinterpret_cast<uintptr_t>(last) - reinterpret_cast<uintptr_t>(first);
}

/** The folder an uninstall works on: the one the command names, else the one of the program. */
inline fs::path install_folder(int argc, char **argv) {
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string_view(argv[i]) == "--install-dir") {
            return argv[i + 1];
        }
    }
    return fs::path(argv[0]).parent_path();
}

inline int run_setup(int argc, char **argv) {
    ShimmyGameDescriptor game{};
    game.id = "dutyfree2000";
    game.title = "DutyFree2000";
    game.version = DF_INSTALLER_VERSION;
    game.executable_name = game.id;
    game.accent_rgb = 0x2563eb;
    game.installer_icon_png = _binary_installer_png_start;
    game.installer_icon_png_size = bytes(game.installer_icon_png, _binary_installer_png_end);
    game.game_icon_png = _binary_game_png_start;
    game.game_icon_png_size = bytes(game.game_icon_png, _binary_game_png_end);
    game.title_banner_png = _binary_dutyfree2000_title_png_start;
    game.title_banner_png_size = bytes(game.title_banner_png, _binary_dutyfree2000_title_png_end);
    // A Portable install keeps the extracted editions, and their saves, in the install folder.
    std::vector<std::string> paths;
    for (auto name : saves) {
        paths.emplace_back(name);
        for (const auto &edition : versions)
            paths.emplace_back(std::string("packs/") + edition.key + "/" + name);
    }
    // A disc image the player put there stays too.
    for (const auto &image : disc_images(install_folder(argc, argv))) {
        paths.push_back(image);
    }
    std::vector<const char *> keep;
    for (auto &path : paths)
        keep.push_back(path.c_str());
    game.preserved_user_paths = keep.data();
    game.preserved_user_path_count = keep.size();
    game.issue_url = "https://github.com/MoAttic/DutyFree2000/issues/new";
    game.support_url = "https://ko-fi.com/moalawi";
    game.install_binary = [](const ShimmyGameDescriptor *, const char *root, char *error,
                             size_t cap, void *) {
        try {
            install_runtime(root);
            write_bundled_files(root);
            return true;
        } catch (const std::exception &e) {
            std::snprintf(error, cap, "%s", e.what());
            return false;
        }
    };
    return shimmy_installer_main(&game, argc, argv);
}

/** The setup program: the window or the uninstaller. */
inline int run_command(int argc, char **argv) {
    auto name = fs::path(argv[0]).filename();
    if (name == "Uninstall.exe" || name == "uninstall-dutyfree2000") {
        char flag[] = "--uninstall";
        std::vector<char *> args(argv, argv + argc);
        args.insert(args.begin() + 1, flag);
        args.push_back(nullptr);
        return run_setup(argc + 1, args.data());
    }
    return run_setup(argc, argv);
}
} // namespace installer
