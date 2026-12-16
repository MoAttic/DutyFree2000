// SPDX-License-Identifier: GPL-3.0-or-later
#include "../native/setup.h"
#include "shortcuts.h"
#include <algorithm>
#include <iostream>
#include <windows.h>
#include <knownfolders.h>
#include <shlobj.h>

using namespace installer;

#ifdef DF_GUI_INSTALLER
namespace {

std::wstring widen(const std::string &s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

fs::path known_folder(REFKNOWNFOLDERID id) {
    PWSTR raw = nullptr;
    if (SHGetKnownFolderPath(id, 0, nullptr, &raw) != S_OK || !raw)
        throw std::runtime_error("Windows system folder unavailable.");
    fs::path result(raw);
    CoTaskMemFree(raw);
    return result;
}

using installer::uninstall_key;

} // namespace

void installer::register_game(const fs::path &directory) {
    auto dest = directory.parent_path();
    auto game = directory / L"dutyfree2000.exe";
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, uninstall_key, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        throw std::runtime_error("Cannot register DutyFree2000. Check user registry permissions.");
    struct KeyCloser {
        HKEY key;
        ~KeyCloser() { RegCloseKey(key); }
    } closer{key};
    auto set_str = [&](const wchar_t *name, const std::wstring &val) {
        if (RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE *>(val.c_str()),
                       static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t))) != ERROR_SUCCESS)
            throw std::runtime_error("Cannot write uninstall registry string.");
    };
    auto set_dword = [&](const wchar_t *name, DWORD val) {
        if (RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE *>(&val), sizeof(val)) != ERROR_SUCCESS)
            throw std::runtime_error("Cannot write uninstall registry number.");
    };
    installer::uninstall_values(dest, versions, widen(DF_INSTALLER_VERSION), set_str, set_dword);
    set_str(L"DisplayName", L"DutyFree2000");
    set_str(L"InstallLocation", dest.wstring());
    set_str(L"DisplayIcon", game.wstring());
    set_str(L"Publisher", L"DutyFree2000");
    set_dword(L"NoModify", 1);
    set_dword(L"NoRepair", 1);
}

void installer::shortcuts(const fs::path &directory, bool menu, bool desktop) {
    auto game = (directory / L"dutyfree2000.exe").u8string();
    auto dir = directory.u8string();
    ShortcutOptions{menu, desktop}.each([&](bool start, const fs::path &name) {
        auto path = known_folder(start ? FOLDERID_Programs : FOLDERID_Desktop) / name;
        fs::create_directories(path.parent_path());
        auto link = path.u8string();
        auto utf8 = [](const std::u8string &s) { return reinterpret_cast<const char *>(s.c_str()); };
        char error[512]{};
        if (!shimmy_desktop_write_windows_lnk(utf8(link), utf8(game), utf8(dir), utf8(game),
                                               "DutyFree2000", error, sizeof error))
            throw std::runtime_error(error);
    });
}
#endif

int wmain(int argc, wchar_t **argv) {
#ifdef DF_GUI_INSTALLER
    if (argc == 1) return run_setup();
#endif
    if (argc != 3) return 2;
    try {
        auto version = install(argv[1], argv[2]);
#ifdef DF_GUI_INSTALLER
        write_bundled_files(argv[2]);
#endif
        std::cout << version << '\n';
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
