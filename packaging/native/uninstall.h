// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <filesystem>
#include <string>
#ifdef _WIN32
#include <windows.h>
#endif

namespace installer {
namespace fs = std::filesystem;
inline constexpr wchar_t uninstall_key[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\DutyFree2000";
inline constexpr const char *saves[] = {"memcards", "options.cfg", "settings.json", "video.cfg"};

inline bool directory(const fs::path &path) {
#ifdef _WIN32
    auto attributes = GetFileAttributesW(path.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
#endif
    return fs::is_directory(fs::symlink_status(path));
}

inline void remove_empty(const fs::path &path) {
    if (directory(path) && fs::is_empty(path)) fs::remove(path);
}

// Only visit setup outputs. Editions can also contain user mods and memory cards.
template<class Editions, class Visit>
void installed_files(const fs::path &root, const Editions &editions, Visit visit) {
    for (auto name : {"README.txt", "LICENSE", "dutyfree2000.png"}) visit(root / name);
    for (const auto &edition : editions) {
        auto dir = root / edition.key;
        if (!directory(dir)) continue;
        for (auto name : {"dutyfree2000.exe", "dutyfree2000", "disc.bin", "version.json",
                          "version.txt", "DutyFree2000.desktop", edition.boot})
            visit(dir / name);
        if (directory(dir / "PAK")) {
            for (const auto &entry : fs::directory_iterator(dir / "PAK")) {
                auto name = entry.path().filename().string();
                if (name.starts_with("asset-") && name.ends_with(".PAK")) visit(entry.path());
            }
        }
    }
}

template<class Editions>
void remove_install(const fs::path &root, const Editions &editions, bool purge) {
    installed_files(root, editions, [](const fs::path &file) { fs::remove(file); });
    auto remove_saves = [&](const fs::path &dir) {
        if (purge)
            for (auto name : saves) fs::remove_all(dir / name);
    };
    if (purge) fs::remove(root / "portable.txt");
    remove_saves(root);
    for (const auto &edition : editions) {
        auto dir = root / edition.key;
        if (!directory(dir)) continue;
        remove_saves(dir);
        remove_empty(dir / "PAK");
        remove_empty(dir);
    }
}

inline void remove_profile(const fs::path &root, const fs::path &profile, bool purge) {
    // A per-user installation can share the profile directory with the running uninstaller.
    if (purge && directory(profile) && !fs::equivalent(profile, root)) fs::remove_all(profile);
}

template<class Editions, class String, class Dword>
void uninstall_values(const fs::path &root, const Editions &editions, const std::wstring &version,
                      String set_string, Dword set_dword) {
    auto exe = root / "Uninstall.exe";
    auto command = L"\"" + exe.wstring() + L"\"";
    auto bytes = fs::file_size(exe);
    installed_files(root, editions, [&](const fs::path &file) {
        if (fs::is_regular_file(fs::symlink_status(file))) bytes += fs::file_size(file);
    });
    set_string(L"DisplayVersion", version);
    set_string(L"UninstallString", command);
    set_string(L"QuietUninstallString", command + L" --quiet");
    set_dword(L"EstimatedSize", (bytes + 1023) / 1024);
}
} // namespace installer
