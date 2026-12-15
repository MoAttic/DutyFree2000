// SPDX-License-Identifier: GPL-3.0-or-later
#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include "../native/editions.h"
#include "../native/uninstall.h"

namespace fs = std::filesystem;
namespace {
constexpr auto title = L"Uninstall DutyFree2000";

bool confirm(bool &purge) {
    TASKDIALOG_BUTTON button{IDOK, L"Uninstall"};
    TASKDIALOGCONFIG dialog{};
    dialog.cbSize = sizeof dialog;
    dialog.hInstance = GetModuleHandleW(nullptr);
    dialog.pszWindowTitle = title;
    dialog.pszMainIcon = MAKEINTRESOURCEW(1);
    dialog.pszMainInstruction = L"Remove DutyFree2000 and all extracted editions?";
    dialog.pszVerificationText = L"Delete save files and settings";
    dialog.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION;
    if (purge) dialog.dwFlags |= TDF_VERIFICATION_FLAG_CHECKED;
    dialog.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    dialog.nDefaultButton = IDCANCEL;
    dialog.cButtons = 1;
    dialog.pButtons = &button;
    int result = 0;
    BOOL checked = FALSE;
    if (FAILED(TaskDialogIndirect(&dialog, &result, nullptr, &checked)))
        throw std::runtime_error("Cannot show uninstall dialog.");
    purge = checked != FALSE;
    return result == IDOK;
}

fs::path folder(REFKNOWNFOLDERID id) {
    PWSTR path = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &path)))
        throw std::runtime_error("Windows folder unavailable.");
    fs::path result(path);
    CoTaskMemFree(path);
    return result;
}

void remove_links() {
    for (auto id : {FOLDERID_Programs, FOLDERID_CommonPrograms}) {
        auto menu = folder(id) / "DutyFree2000";
        if (!installer::directory(menu)) continue;
        fs::remove(menu / "DutyFree2000.lnk");
        installer::remove_empty(menu);
    }
    for (auto id : {FOLDERID_Desktop, FOLDERID_PublicDesktop})
        fs::remove(folder(id) / "DutyFree2000.lnk");
}

// cmd waits for EOF on its input. Only this process owns the write end, until exit.
// Resolve the directory through the child's working directory, never shell arguments.
void self_cleanup(const fs::path &root) {
    wchar_t system[MAX_PATH];
    auto length = GetSystemDirectoryW(system, MAX_PATH);
    if (!length || length >= MAX_PATH) throw std::runtime_error("Cannot locate cmd.exe.");
    auto cmd = fs::path(system) / "cmd.exe";
    SECURITY_ATTRIBUTES attrs{sizeof attrs, nullptr, TRUE};
    HANDLE input, writer;
    if (!CreatePipe(&input, &writer, &attrs, 0) || !SetHandleInformation(writer, HANDLE_FLAG_INHERIT, 0))
        throw std::runtime_error("Cannot create cleanup pipe.");
    STARTUPINFOW start{};
    start.cb = sizeof start;
    start.dwFlags = STARTF_USESTDHANDLES;
    start.hStdInput = input;
    start.hStdOutput = start.hStdError = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE,
                                                    &attrs, OPEN_EXISTING, 0, nullptr);
    if (start.hStdOutput == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot open cleanup output.");
    PROCESS_INFORMATION child{};
    wchar_t command[] = L"cmd.exe /d /v:off /c set /p wait= & del /f /q Uninstall.exe & cd .. & rd \"%CD%\"";
    if (!CreateProcessW(cmd.c_str(), command, nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                        nullptr, root.c_str(), &start, &child))
        throw std::runtime_error("Cannot start cleanup.");
    CloseHandle(input);
    CloseHandle(start.hStdOutput);
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
}
} // namespace

int wmain(int argc, wchar_t **argv) {
    bool quiet = false, purge = false;
    for (int i = 1; i < argc; ++i) {
        std::wstring arg = argv[i];
        if (arg == L"--quiet") quiet = true;
        else if (arg == L"--purge-saves") purge = true;
        else return 2;
    }
    try {
        if (!quiet && !confirm(purge)) return 0;
        std::wstring path(32768, 0);
        auto length = GetModuleFileNameW(nullptr, path.data(), path.size());
        if (!length || length >= path.size()) return 1;
        path.resize(length);
        auto root = fs::path(path).parent_path();
        installer::remove_install(root, installer::versions, purge);
        installer::remove_profile(root, folder(FOLDERID_LocalAppData) / "DutyFree2000", purge);
        remove_links();
        for (HKEY hive : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
            auto status = RegDeleteTreeW(hive, installer::uninstall_key);
            if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND && status != ERROR_PATH_NOT_FOUND)
                throw std::runtime_error("Cannot remove registry entry.");
        }
        self_cleanup(root);
        return 0;
    } catch (const std::exception &e) {
        if (!quiet) MessageBoxA(nullptr, e.what(), "Uninstall failed. Close the game and retry.", MB_ICONERROR);
        return 1;
    }
}
