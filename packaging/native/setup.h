// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "install.h"
#include <iostream>
#ifdef DF_GUI_INSTALLER
#include "editions.h"
#include "uninstall.h"
#include <array>
#include <cstdio>
#include <shimmy/desktop.h>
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
template <class Action> bool attempt(char *error, size_t cap, Action action) {
    try {
        action();
        return true;
    } catch (const std::exception &e) {
        std::snprintf(error, cap, "%s", e.what());
        return false;
    }
}

inline size_t bytes(const uint8_t *first, const uint8_t *last) {
    return reinterpret_cast<uintptr_t>(last) - reinterpret_cast<uintptr_t>(first);
}

inline void write_icon(const fs::path &root) {
    auto icon = output(root / "dutyfree2000.png");
    icon->write(reinterpret_cast<const char *>(_binary_game_png_start),
                static_cast<std::streamsize>(bytes(_binary_game_png_start, _binary_game_png_end)));
    icon->flush();
}

inline int run_setup(int argc, char **argv) {
    std::array<ShimmyEdition, std::size(versions)> editions{};
    for (size_t i = 0; i < editions.size(); ++i)
        editions[i] = {versions[i].key, versions[i].name};
    fs::path directory;
    ShimmyGameDescriptor game{};
    game.id = "dutyfree2000";
    game.title = "DutyFree2000";
    game.version = DF_INSTALLER_VERSION;
    game.executable_name = game.id;
    game.accent_rgb = 0x2563eb;
    game.media_label = "TimeSplitters disc image";
    game.media_filter = "*.iso;*.bin;*.chd";
    game.installer_icon_png = _binary_installer_png_start;
    game.installer_icon_png_size = bytes(game.installer_icon_png, _binary_installer_png_end);
    game.game_icon_png = _binary_game_png_start;
    game.game_icon_png_size = bytes(game.game_icon_png, _binary_game_png_end);
    game.title_banner_png = _binary_dutyfree2000_title_png_start;
    game.title_banner_png_size = bytes(game.title_banner_png, _binary_dutyfree2000_title_png_end);
    game.editions = editions.data();
    game.edition_count = editions.size();
    game.pack_schema_version = DF_PACK_SCHEMA_VERSION;
    // Staging uses paths relative to an edition. Removal uses the whole install root.
    std::vector<std::string> paths;
    for (auto name : saves) {
        paths.emplace_back(name);
        for (const auto &edition : versions)
            paths.emplace_back(std::string(edition.key) + "/" + name);
    }
    std::vector<const char *> keep;
    for (auto &path : paths)
        keep.push_back(path.c_str());
    game.preserved_user_paths = keep.data();
    game.preserved_user_path_count = keep.size();
    game.issue_url = "https://github.com/MoAttic/DutyFree2000/issues/new";
    game.support_url = "https://ko-fi.com/moalawi";
    game.userdata = &directory;
    game.validate_media = [](const char *path, char *key, size_t n, char *label, size_t m,
                             char *error, size_t cap, void *) {
        return attempt(error, cap, [&] {
            auto id = validate_disc(path);
            for (auto &edition : versions)
                if (edition.key == id) {
                    std::snprintf(key, n, "%s", edition.key);
                    std::snprintf(label, m, "%s", edition.name);
                    return;
                }
            throw std::runtime_error("Unsupported edition. Choose another disc.");
        });
    };
    game.extract_media = [](const char *source, const char *stage, const char *edition,
                            ShimmyProgressFn report, void *data, char *error, size_t cap, void *) {
        return attempt(error, cap, [&] {
            fs::path root = fs::path(stage).parent_path();
            if (!edition || !*edition || !root.is_absolute() || root == root.root_path())
                throw std::runtime_error(
                    "Invalid destination. Choose an edition folder under your profile.");
            auto target = root / edition;
            if (df::host::exists(target) && !df::host::is_dir(target))
                throw std::runtime_error("Invalid edition folder. Choose another location.");
            extract(
                source, stage,
                [&](int value, const std::string &step) {
                    if (report)
                        report(value, step.c_str(), data);
                },
                edition);
        });
    };
    game.install_binary = [](const ShimmyGameDescriptor *, const char *root, const char *edition,
                             char *error, size_t cap, void *data) {
        return attempt(error, cap, [&] {
            auto &dir = *static_cast<fs::path *>(data);
            // The binary sits at the install root. Packs live under packs/<edition_key>.
            dir = edition && *edition ? fs::path(root) / edition : fs::path(root);
            install_runtime(dir, dir);
            write_bundled_files(root);
        });
    };
    game.register_shortcuts = [](const ShimmyGameDescriptor *desc, const char *, const char *,
                                 const char *icon, bool desktop, bool menu, char *error, size_t cap,
                                 void *data) {
        auto dir = static_cast<fs::path *>(data)->string();
        char binary[4096]{};
        return shimmy_desktop_clean_binary_path(desc, dir.c_str(), binary, sizeof binary) &&
               shimmy_desktop_register_shortcuts(desc, dir.c_str(), binary, icon, desktop, menu,
                                                 error, cap);
    };
    game.launch_game = [](const ShimmyGameDescriptor *desc, const char *, const char *, char *error,
                          size_t cap, void *data) {
        auto &dir = *static_cast<fs::path *>(data);
        char binary[4096]{};
        return shimmy_desktop_clean_binary_path(desc, dir.string().c_str(), binary,
                                                sizeof binary) &&
               shimmy_desktop_launch_binary(binary, dir.string().c_str(), error, cap);
    };
    return shimmy_installer_main(&game, argc, argv);
}
} // namespace installer
#endif

namespace installer {
/** The setup program: the window, the uninstaller or an install from the command line. */
inline int run_command(int argc, char **argv) {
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
} // namespace installer
