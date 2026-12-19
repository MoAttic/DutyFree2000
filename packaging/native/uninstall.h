// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <filesystem>
#include <string>
#ifdef _WIN32
#include <windows.h>
#endif

namespace installer {
namespace fs = std::filesystem;
inline constexpr const char *saves[] = {"memcards", "options.cfg", "settings.json", "video.cfg",
                                        "mods",     "settings",    "user"};

inline bool directory(const fs::path &path) {
#ifdef _WIN32
    auto attributes = GetFileAttributesW(path.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
        return false;
#endif
    return fs::is_directory(fs::symlink_status(path));
}

} // namespace installer
