// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "host.h"
#include <filesystem>
#include <string>
#include <vector>

namespace installer {
namespace fs = std::filesystem;
inline constexpr const char *saves[] = {"memcards", "options.cfg", "settings.json", "video.cfg",
                                        "mods",     "settings",    "user"};

/**
 * The names of the disc images a player put straight into a folder. An uninstall that keeps the user
 * data keeps them, since a disc image of the player is never deleted.
 */
inline std::vector<std::string> disc_images(const fs::path &folder) {
    std::vector<std::string> names;
    if (!df::host::is_dir(folder)) {
        return names;
    }
    for (const auto &entry : df::host::list(folder)) {
        std::string extension = entry.extension().string();
        for (char &c : extension) {
            if (c >= 'A' && c <= 'Z') {
                c = static_cast<char>(c - 'A' + 'a');
            }
        }
        const bool image = extension == ".iso" || extension == ".bin" || extension == ".chd";
        if (image && df::host::is_file(entry)) {
            names.push_back(entry.filename().string());
        }
    }
    return names;
}

} // namespace installer
