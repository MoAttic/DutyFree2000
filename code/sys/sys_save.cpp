// SPDX-License-Identifier: GPL-3.0-or-later
// The two memory cards of the player: the folder of their images, which of them are in, and the
// handles of their open files. The sys_mc units hold the format of an image.
#include "sys_save.h"
#include "sys_diagnostics.h"
#include "sys_public.h"
#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include <windows.h>

#include <knownfolders.h>
#include <shlobj.h>
#endif

namespace dfs::sys::save {
namespace fs = std::filesystem;

namespace {
/** The cards that the host holds, one for each port. */
constexpr unsigned kCards = 2;
/** Path of the card folder when no better place is known. */
constexpr const char *kFallbackDir = "memcards";
/** Folder names that hold the user data. */
constexpr const char *kPortableUserDir = "user";
constexpr const char *kWindowsAppDir = "DutyFree2000";
constexpr const char *kUnixAppDir = "dutyfree2000";
constexpr const char *kUnixLocalDir = ".local";
constexpr const char *kUnixShareDir = "share";
/** Image file names of the two cards. */
constexpr const char *kImages[kCards] = {"mc0.ps2", "mc1.ps2"};

fs::path directory;
mc::Card cards[kCards];
bool inserted[kCards]{};
int next_file = 0;

/** Mounts or flushes one card toward the wanted state and tells whether that worked. */
bool apply_card(unsigned port, bool wanted, bool &mounted) {
    if (wanted && !inserted[port]) {
        if (!cards[port].mount(directory / kImages[port])) {
            return false;
        }
        mounted = true;
    }
    return !(!wanted && inserted[port] && cards[port].flush() < 0);
}

/** Drops the cards that this call mounted below a port after a later port failed. */
void unmount_new(const bool (&mounted)[kCards], unsigned upto) {
    for (unsigned j = 0; j < upto; ++j) {
        if (mounted[j]) {
            cards[j] = {};
        }
    }
}

/** Writes both cards back and takes them out. False when a card cannot be written. */
bool take_out() {
    for (unsigned port = 0; port < kCards; ++port) {
        if (cards[port].flush() < 0) {
            return false;
        }
        cards[port] = {};
        inserted[port] = false;
    }
    next_file = 0;
    return true;
}

#ifdef _WIN32
/** Finds the card folder on Windows from the override, the portable folder or the known folder. */
fs::path windows_card_dir(const char *d, const fs::path &portable) {
    if (d && *d)
        return d;
    if (!portable.empty())
        return portable / kPortableUserDir / kFallbackDir;
    if (const wchar_t *lad = host_env_wide(L"LOCALAPPDATA"); lad && *lad)
        return fs::path(lad) / kWindowsAppDir / kFallbackDir;
    PWSTR known = nullptr;
    fs::path result = kFallbackDir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &known)) && known &&
        *known)
        result = fs::path(known) / kWindowsAppDir / kFallbackDir;
    if (known)
        CoTaskMemFree(known);
    return result;
}
#endif
} // namespace

fs::path folder(const FolderInputs &in) {
    const char *explicit_dir = in.explicit_dir, *local_app_data = in.local_app_data;
    const char *xdg_data_home = in.xdg_data_home, *home = in.home;
    const bool is_windows = in.is_windows;
    const fs::path &portable_dir = in.portable_dir;
    if (explicit_dir && *explicit_dir) {
        return explicit_dir;
    }
    if (!portable_dir.empty()) {
        return portable_dir / kPortableUserDir / kFallbackDir;
    }
    if (is_windows) {
        if (local_app_data && *local_app_data) {
            return fs::path(local_app_data) / kWindowsAppDir / kFallbackDir;
        }
        return kFallbackDir;
    }
    if (xdg_data_home && *xdg_data_home) {
        return fs::path(xdg_data_home) / kUnixAppDir / kFallbackDir;
    }
    if (home && *home) {
        return fs::path(home) / kUnixLocalDir / kUnixShareDir / kUnixAppDir / kFallbackDir;
    }
    return kFallbackDir;
}

bool open_folder(const char *override_dir) {
    if (!take_out()) {
        return false;
    }
    const auto portable = resolve_portable_dir(executable_dir());
#ifdef _WIN32
    directory = windows_card_dir(override_dir, portable);
#elif defined(__ANDROID__)
    directory = folder({override_dir, nullptr, false, portable});
#else
    directory = folder(
        {override_dir, nullptr, false, portable, host_env("XDG_DATA_HOME"), host_env("HOME")});
#endif
    return insert(true, false);
}

bool insert(bool first, bool second) {
    const bool wanted[kCards] = {first, second};
    bool mounted[kCards]{};
    for (unsigned port = 0; port < kCards; ++port) {
        if (!apply_card(port, wanted[port], mounted[port])) {
            unmount_new(mounted, port);
            return false;
        }
    }
    for (unsigned port = 0; port < kCards; ++port) {
        if (!wanted[port]) {
            cards[port] = {};
        }
        inserted[port] = wanted[port];
    }
    return true;
}

mc::Card *card(uint32_t port, uint32_t slot) {
    return port < kCards && slot == 0 && inserted[port] ? &cards[port] : nullptr;
}

mc::Card &card_of(int file) {
    return cards[static_cast<unsigned>(file) % kCards];
}

int open(uint32_t port, uint32_t slot, const std::string &path, unsigned flags) {
    mc::Card *const held = card(port, slot);
    if (!held) {
        return kNoCard;
    }
    const int file =
        held->open(path, flags, next_file * static_cast<int>(kCards) + static_cast<int>(port));
    if (file >= 0 && !(flags & kMakeFolder)) {
        ++next_file;
    }
    return file;
}
} // namespace dfs::sys::save
