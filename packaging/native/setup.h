// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "install.h"
#ifdef DF_GUI_INSTALLER
#include "editions.h"
#include "uninstall.h"
#include <shimmy/desktop.h>
#include <array>
#include <cstdio>

extern "C" {
extern const uint8_t _binary_dutyfree2000_title_png_start[], _binary_dutyfree2000_title_png_end[];
extern const uint8_t _binary_installer_png_start[], _binary_installer_png_end[];
extern const uint8_t _binary_game_png_start[], _binary_game_png_end[];
}

namespace installer {
void register_game(const fs::path &directory);
void shortcuts(const fs::path &directory, bool menu, bool desktop);

template<class Action>
bool attempt(char *error, size_t cap, Action action) {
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
    icon.write(reinterpret_cast<const char *>(_binary_game_png_start), bytes(_binary_game_png_start, _binary_game_png_end));
    icon.close();
}

inline int run_setup() {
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
    static constexpr const char *keep[]{"memcards", "mods", "settings", "settings.json", "options.cfg", "user"};
    game.preserved_user_paths = keep;
    game.preserved_user_path_count = std::size(keep);
    game.issue_url = "https://github.com/MoAttic/DutyFree2000/issues/new";
    game.support_url = "https://ko-fi.com/moalawi";
    game.userdata = &directory;
    game.validate_media = [](const char *path, char *key, size_t n, char *label, size_t m,
                             char *error, size_t cap, void *) {
        return attempt(error, cap, [&] {
            auto id = validate_disc(path);
            for (auto &edition : versions) if (edition.key == id) {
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
                throw std::runtime_error("Invalid destination. Choose an edition folder under your profile.");
            auto target = root / edition;
            if (fs::exists(target) && !installer::directory(target))
                throw std::runtime_error("Invalid edition folder. Choose another location.");
            extract(source, stage, [&](int value, const std::string &step) {
                if (report) report(value, step.c_str(), data);
            }, edition);
        });
    };
    game.install_binary = [](const ShimmyGameDescriptor *, const char *root, const char *edition,
                             char *error, size_t cap, void *data) {
        return attempt(error, cap, [&] {
            auto &dir = *static_cast<fs::path *>(data);
            dir = fs::path(root) / edition;
            install_runtime(dir, dir);
            write_bundled_files(root);
        });
    };
    game.register_shortcuts = [](const ShimmyGameDescriptor *, const char *, const char *, const char *,
                                 bool desktop, bool menu, char *error, size_t cap, void *data) {
        return attempt(error, cap, [&] { shortcuts(*static_cast<fs::path *>(data), menu, desktop); });
    };
    game.launch_game = [](const ShimmyGameDescriptor *, const char *, const char *,
                          char *error, size_t cap, void *data) {
        auto &dir = *static_cast<fs::path *>(data);
#ifdef _WIN32
        auto binary = dir / "dutyfree2000.exe";
#else
        auto binary = dir / "dutyfree2000";
#endif
        return shimmy_desktop_launch_binary(binary.string().c_str(), dir.string().c_str(), error, cap);
    };
    int result = shimmy_run_gui(&game);
    // The wizard writes its marker after the binary callback finishes.
    if (!result && !directory.empty() && !fs::exists(directory.parent_path() / "portable.txt")) {
        try {
            register_game(directory);
        } catch (const std::exception &e) {
            std::fprintf(stderr, "%s\n", e.what());
            return 1;
        }
    }
    return result;
}
} // namespace installer
#endif
