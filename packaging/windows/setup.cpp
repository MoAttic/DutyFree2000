// SPDX-License-Identifier: GPL-3.0-or-later
#include "../native/setup.h"
#include "shortcuts.h"
#include <algorithm>
#include <iostream>
#include <windows.h>
#include <knownfolders.h>
#include <shlobj.h>
#include <wrl/client.h>
#ifdef DF_GUI_INSTALLER
#include <gdiplus.h>
#include <commctrl.h>
#endif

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

constexpr wchar_t title[] = L"DutyFree2000 Setup";
constexpr int logo_id = 100, version_id = 101, start_id = 102, desktop_id = 103;

class TitleBanner {
    ULONG_PTR token{};
    IStream *stream{};
    Gdiplus::Bitmap *image{};

public:
    TitleBanner() {
        Gdiplus::GdiplusStartupInput input;
        if (Gdiplus::GdiplusStartup(&token, &input, nullptr) != Gdiplus::Ok) return;
        if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) return;
        ULONG written{};
        if (FAILED(stream->Write(_binary_dutyfree2000_title_png_start, static_cast<ULONG>(title_size), &written)) ||
            written != title_size || FAILED(stream->Seek({}, STREAM_SEEK_SET, nullptr))) return;
        image = Gdiplus::Bitmap::FromStream(stream);
        if (image && image->GetLastStatus() != Gdiplus::Ok) {
            delete image;
            image = nullptr;
        }
    }

    ~TitleBanner() {
        delete image;
        if (stream) stream->Release();
        if (token) Gdiplus::GdiplusShutdown(token);
    }

    void draw(HDC dc, RECT area) const {
        FillRect(dc, &area, GetSysColorBrush(COLOR_BTNFACE));
        if (image && image->GetWidth() && image->GetHeight()) {
            const float w = static_cast<float>(area.right - area.left);
            const float h = static_cast<float>(area.bottom - area.top);
            const float iw = static_cast<float>(image->GetWidth());
            const float ih = static_cast<float>(image->GetHeight());
            const float scale = std::min(w / iw, h / ih);
            const float dw = iw * scale;
            const float dh = ih * scale;
            const Gdiplus::RectF dest(area.left + (w - dw) * 0.5f, area.top + (h - dh) * 0.5f, dw, dh);
            Gdiplus::Graphics graphics(dc);
            graphics.SetCompositingMode(Gdiplus::CompositingModeSourceOver);
            graphics.SetCompositingQuality(Gdiplus::CompositingQualityHighQuality);
            graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
            graphics.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
            graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
            Gdiplus::ImageAttributes attrs;
            attrs.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
            if (graphics.DrawImage(image, dest, 0.0f, 0.0f, iw, ih, Gdiplus::UnitPixel, &attrs) == Gdiplus::Ok)
                return;
        }
        DrawTextW(dc, L"DutyFree2000", -1, &area, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
};

fs::path known_folder(REFKNOWNFOLDERID id) {
    PWSTR raw = nullptr;
    if (SHGetKnownFolderPath(id, 0, nullptr, &raw) != S_OK || !raw)
        throw std::runtime_error("Windows system folder unavailable.");
    fs::path result(raw);
    CoTaskMemFree(raw);
    return result;
}

fs::path program_files_dir() {
    PWSTR raw = nullptr;
    if (SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &raw) == S_OK && raw) {
        fs::path result(raw);
        CoTaskMemFree(raw);
        return result;
    }
    for (const wchar_t *var : {L"ProgramW6432", L"ProgramFiles"}) {
        wchar_t buf[MAX_PATH]{};
        DWORD n = GetEnvironmentVariableW(var, buf, static_cast<DWORD>(std::size(buf)));
        if (n > 0 && n < std::size(buf)) return fs::path(buf);
    }
    throw std::runtime_error("Windows Program Files folder unavailable.");
}

struct Apartment {
    HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ~Apartment() {
        if (SUCCEEDED(result)) CoUninitialize();
    }
};

void save_shortcut(const fs::path &path, const fs::path &game, const fs::path &directory) {
    Microsoft::WRL::ComPtr<IShellLinkW> link;
    Microsoft::WRL::ComPtr<IPersistFile> file;
    fs::create_directories(path.parent_path());
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW,
                                reinterpret_cast<void **>(link.GetAddressOf()))) ||
        FAILED(link->SetPath(game.c_str())) ||
        FAILED(link->SetWorkingDirectory(directory.c_str())) ||
        FAILED(link->SetDescription(L"DutyFree2000")) ||
        FAILED(link->SetIconLocation(game.c_str(), 0)) ||
        FAILED(link->QueryInterface(IID_IPersistFile, reinterpret_cast<void **>(file.GetAddressOf()))) ||
        FAILED(file->Save(path.c_str(), TRUE)))
        throw std::runtime_error("Shortcut creation failed. Create the shortcut manually.");
}

using installer::uninstall_key;

installer::Notice existing_edition(const fs::path &root) {
    return installer::detect(root, versions, "dutyfree2000.exe", DF_INSTALLER_VERSION);
}

bool read_reg_string(HKEY hive, const wchar_t *name, std::wstring &out) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(hive, uninstall_key, 0, KEY_READ, &key) != ERROR_SUCCESS) return false;
    DWORD type = 0, size = 0;
    bool ok = false;
    if (RegQueryValueExW(key, name, nullptr, &type, nullptr, &size) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ) && size >= sizeof(wchar_t)) {
        std::wstring buf(size / sizeof(wchar_t), L'\0');
        if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<LPBYTE>(buf.data()), &size) == ERROR_SUCCESS) {
            while (!buf.empty() && buf.back() == L'\0') buf.pop_back();
            if (!buf.empty()) {
                out = std::move(buf);
                ok = true;
            }
        }
    }
    RegCloseKey(key);
    return ok;
}

bool read_reg_bool(HKEY hive, const wchar_t *name, bool &out) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(hive, uninstall_key, 0, KEY_READ, &key) != ERROR_SUCCESS) return false;
    DWORD type = 0, value = 0, size = sizeof(value);
    bool ok = RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<LPBYTE>(&value), &size) == ERROR_SUCCESS &&
              type == REG_DWORD;
    RegCloseKey(key);
    if (ok) out = (value != 0);
    return ok;
}

bool try_known_folder(REFKNOWNFOLDERID id, fs::path &out) {
    PWSTR raw = nullptr;
    if (SHGetKnownFolderPath(id, 0, nullptr, &raw) != S_OK || !raw) return false;
    out = fs::path(raw);
    CoTaskMemFree(raw);
    return true;
}

void detect_existing_install(fs::path &dest, ShortcutOptions &options, installer::Notice &notice) {
    bool found = false;
    HKEY found_hive = nullptr;
    for (HKEY hive : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
        std::wstring loc;
        std::error_code ec;
        if (read_reg_string(hive, L"InstallLocation", loc) && fs::is_directory(fs::path(loc), ec)) {
            dest = fs::path(loc);
            notice = existing_edition(dest);
            found = true;
            found_hive = hive;
            break;
        }
    }
    if (!found) {
        auto pf = program_files_dir() / L"DutyFree2000";
        notice = existing_edition(pf);
        if (!notice.text.empty()) {
            dest = pf;
            found = true;
        } else {
            fs::path local_app;
            if (try_known_folder(FOLDERID_LocalAppData, local_app))
                notice = existing_edition(local_app / L"DutyFree2000");
            if (!notice.text.empty()) {
                dest = local_app / L"DutyFree2000";
                found = true;
            } else {
                dest = pf;
            }
        }
    }
    if (!found) return;
    bool start_opt = true, desk_opt = true;
    bool has_start = found_hive && read_reg_bool(found_hive, L"StartMenuShortcut", start_opt);
    bool has_desk = found_hive && read_reg_bool(found_hive, L"DesktopShortcut", desk_opt);
    if (has_start) {
        options.start_menu = start_opt;
    } else {
        std::error_code ec;
        fs::path cp, up;
        bool exists = (try_known_folder(FOLDERID_CommonPrograms, cp) &&
                       fs::is_regular_file(cp / L"DutyFree2000" / L"DutyFree2000.lnk", ec)) ||
                      (try_known_folder(FOLDERID_Programs, up) &&
                       fs::is_regular_file(up / L"DutyFree2000" / L"DutyFree2000.lnk", ec));
        options.start_menu = exists;
    }
    if (has_desk) {
        options.desktop = desk_opt;
    } else {
        std::error_code ec;
        fs::path pd, ud;
        bool exists = (try_known_folder(FOLDERID_PublicDesktop, pd) &&
                       fs::is_regular_file(pd / L"DutyFree2000.lnk", ec)) ||
                      (try_known_folder(FOLDERID_Desktop, ud) &&
                       fs::is_regular_file(ud / L"DutyFree2000.lnk", ec));
        options.desktop = exists;
    }
}

void write_uninstall_entry(const fs::path &dest, const fs::path &game, const ShortcutOptions &options) {
    for (HKEY hive : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
        HKEY key = nullptr;
        if (RegCreateKeyExW(hive, uninstall_key, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS)
            continue;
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
        set_dword(L"StartMenuShortcut", options.start_menu ? 1 : 0);
        set_dword(L"DesktopShortcut", options.desktop ? 1 : 0);
        return;
    }
    throw std::runtime_error("Cannot register DutyFree2000. Run setup as administrator.");
}

enum Control {
    header_id = 110, heading_id, path_id, browse_id, clear_id, back_id,
    play_id, status_id, bar_id
};
constexpr UINT progress_message = WM_APP + 1, complete_message = WM_APP + 2;
using Layout = installer::Layout;

struct SetupDialog : Setup {
    HWND window{};
    TitleBanner banner;
    ShortcutOptions options;
    HFONT bold{};
    HANDLE worker{};
    std::string failure;

    ~SetupDialog() {
        if (bold) DeleteObject(bold);
        if (worker) CloseHandle(worker);
    }

    HWND add(const wchar_t *type, int id, const std::wstring &text, DWORD style,
             int x, int y, int width, int height) {
        RECT bounds{x, y, x + width, y + height};
        MapDialogRect(window, &bounds);
        auto child = CreateWindowExW(0, type, text.c_str(), WS_CHILD | WS_VISIBLE | style,
            bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
            window, reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
        if (!child) throw std::runtime_error("Setup control unavailable. Restart setup.");
        auto font = SendMessageW(window, WM_GETFONT, 0, 0);
        if (!font) font = reinterpret_cast<LRESULT>(GetStockObject(DEFAULT_GUI_FONT));
        SendMessageW(child, WM_SETFONT, id == heading_id && bold ? reinterpret_cast<WPARAM>(bold) : font, TRUE);
        return child;
    }

    void label(const std::wstring &text, int y, int height = 14, int id = -1, DWORD style = 0) {
        add(L"STATIC", id, text, SS_NOPREFIX | style, Layout::margin, y, Layout::content, height);
    }

    void button(int id, const std::wstring &text, int x, int y) {
        add(L"BUTTON", id, text, WS_TABSTOP | (id == IDOK ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON),
            x, y, Layout::button, 16);
    }

    void check(int id, const wchar_t *text, int y, bool on) {
        add(L"BUTTON", id, text, WS_TABSTOP | BS_AUTOCHECKBOX, Layout::margin, y, Layout::content, 14);
        CheckDlgButton(window, id, on ? BST_CHECKED : BST_UNCHECKED);
    }

    void comparison() {
        if (!notice.text.empty())
            add(L"EDIT", version_id, widen(notice.text), ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL |
                WS_TABSTOP, Layout::margin, 145, Layout::content, 36);
    }

    void show() {
        SendMessageW(window, WM_SETREDRAW, FALSE, 0);
        while (auto child = GetWindow(window, GW_CHILD)) DestroyWindow(child);
        add(L"STATIC", -1, L"", SS_ETCHEDFRAME, 5, 5, Layout::width - 10, Layout::footer - 13);
        add(L"STATIC", header_id, L"", SS_OWNERDRAW, 7, 7, Layout::width - 14, 22);
        auto heading = [&](const wchar_t *text) { label(text, 39, 17, heading_id); };
        auto edition = widen(edition_name());
        auto folder = [&] { label(dest.wstring(), 81, 16, -1, SS_PATHELLIPSIS); };
        int focus = IDOK;
        switch (wizard.step) {
        case Step::Disc:
            heading(L"Choose your TimeSplitters disc image");
            label(L"Select an ISO, BIN or CHD of USA v2.00, USA v1.10 or Europe.", 64, 24);
            label(source.empty() ? L"No image selected" : source.wstring(), 94, 17, path_id, SS_PATHELLIPSIS);
            button(browse_id, L"B&rowse...", Layout::margin, 119);
            button(clear_id, L"&Clear", Layout::margin + Layout::button + Layout::gap, 119);
            if (source.empty()) focus = browse_id;
            break;
        case Step::Welcome:
            heading(L"Welcome to DutyFree2000");
            label(L"", 56, 66, logo_id, SS_OWNERDRAW);
            label(edition, 127);
            comparison();
            break;
        case Step::Folder:
            heading(L"Install folder and shortcuts");
            label(L"Choose a folder for DutyFree2000.", 60);
            add(L"EDIT", path_id, dest.wstring(), WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL,
                Layout::margin, 78, Layout::content - Layout::button - Layout::gap, 16);
            button(browse_id, L"B&rowse...", Layout::right - Layout::button, 78);
            check(start_id, L"Create Start Menu shortcut", 110, options.start_menu);
            check(desktop_id, L"Create Desktop shortcut", 130, options.desktop);
            break;
        case Step::Upgrade:
            heading(L"Upgrade the existing copy?");
            label(L"Setup found DutyFree2000 in this folder.", 61);
            folder();
            label(L"Your saves and settings will stay intact.", 108);
            comparison();
            break;
        case Step::Ready:
            heading(wizard.upgrade ? L"Ready to upgrade" : L"Ready to install");
            label(edition, 61);
            folder();
            label(std::wstring(L"Start Menu shortcut: ") + (options.start_menu ? L"Yes" : L"No"), 104);
            label(std::wstring(L"Desktop shortcut: ") + (options.desktop ? L"Yes" : L"No"), 122);
            label(L"Setup will place Uninstall.exe in the install folder.", 148, 24);
            break;
        case Step::Installing:
            heading(wizard.upgrade ? L"Upgrading DutyFree2000" : L"Installing DutyFree2000");
            label(L"Preparing disc image", 82, 18, status_id);
            add(PROGRESS_CLASSW, bar_id, L"", PBS_SMOOTH, Layout::margin, 106, Layout::content, 14);
            break;
        case Step::Complete:
            if (wizard.error.empty()) {
                heading(L"Setup is complete");
                label(edition, 61);
                folder();
                check(play_id, L"&Play DutyFree2000 now", 119, true);
            } else {
                heading(L"Setup failed");
                add(L"EDIT", -1, widen(wizard.error), WS_TABSTOP | WS_VSCROLL | ES_MULTILINE |
                    ES_READONLY | ES_AUTOVSCROLL, Layout::margin, 64, Layout::content, 112);
            }
            break;
        }
        button(back_id, L"< &Back", Layout::back, Layout::footer);
        button(IDOK, L"&" + widen(wizard.action()), Layout::back + Layout::button + Layout::gap, Layout::footer);
        button(IDCANCEL, L"Cancel", Layout::right - Layout::button, Layout::footer);
        EnableWindow(GetDlgItem(window, back_id), wizard.can_back());
        EnableWindow(GetDlgItem(window, IDOK), wizard.interactive());
        EnableWindow(GetDlgItem(window, IDCANCEL), wizard.can_cancel());
        SendMessageW(window, DM_SETDEFID, IDOK, 0);
        SendMessageW(window, WM_SETREDRAW, TRUE, 0);
        RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
        if (wizard.interactive()) SendMessageW(window, WM_NEXTDLGCTL, WPARAM(GetDlgItem(window, focus)), TRUE);
    }

    void browse() {
        Microsoft::WRL::ComPtr<IFileOpenDialog> picker;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(picker.GetAddressOf()))))
            throw std::runtime_error("Picker unavailable. Restart setup.");
        bool folder = wizard.step == Step::Folder;
        COMDLG_FILTERSPEC filter{L"Disc images (*.iso, *.bin, *.chd)", L"*.iso;*.bin;*.chd"};
        if (FAILED(picker->SetOptions(FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST |
                                     (folder ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST))) ||
            (!folder && FAILED(picker->SetFileTypes(1, &filter))))
            throw std::runtime_error("Picker configuration failed. Restart setup.");
        auto result = picker->Show(window);
        if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return;
        Microsoft::WRL::ComPtr<IShellItem> item;
        PWSTR path{};
        if (FAILED(result) || FAILED(picker->GetResult(item.GetAddressOf())) ||
            FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
            throw std::runtime_error("Selection unavailable. Choose a local path.");
        if (!folder) source = path;
        SetDlgItemTextW(window, path_id, path);
        CoTaskMemFree(path);
        SendMessageW(window, WM_NEXTDLGCTL, WPARAM(GetDlgItem(window, IDOK)), TRUE);
    }

    static DWORD WINAPI run(void *arg) {
        auto &s = *static_cast<SetupDialog *>(arg);
        try {
            Progress progress = [&](int value, const std::string &text) {
                SendMessageW(s.window, progress_message, value, LPARAM(widen(text).c_str()));
            };
            auto version = install(s.source, s.dest, s.wizard.upgrade, progress, s.wizard.edition);
            progress(91, "Writing Uninstall.exe");
            write_bundled_files(s.dest);
            auto directory = s.dest / version;
            auto game = directory / L"dutyfree2000.exe";
            progress(94, "Registering DutyFree2000");
            write_uninstall_entry(s.dest, game, s.options);
            progress(97, "Creating shortcuts");
            Apartment apartment;
            s.options.each([&](bool start, const fs::path &relative) {
                if (FAILED(apartment.result))
                    throw std::runtime_error("Shell unavailable. Create the shortcut manually.");
                auto folder = known_folder(start ? FOLDERID_CommonPrograms : FOLDERID_PublicDesktop);
                save_shortcut(folder / relative, game, directory);
            });
            progress(100, "Setup is complete");
        } catch (const std::exception &e) {
            s.failure = e.what();
        }
        PostMessageW(s.window, complete_message, 0, 0);
        return 0;
    }

    void command(int id) {
        if (!wizard.interactive()) return;
        if (id == IDCANCEL) {
            if (wizard.can_cancel()) wizard.cancel();
            else wizard.next();
            EndDialog(window, IDCANCEL);
            return;
        }
        if (id == browse_id) return browse();
        if (id == clear_id) {
            source.clear();
            SetDlgItemTextW(window, path_id, L"No image selected");
            return;
        }
        if (id != back_id && id != IDOK) return;
        if (wizard.step == Step::Folder) {
            auto edit = GetDlgItem(window, path_id);
            std::wstring value(GetWindowTextLengthW(edit) + 1, L'\0');
            value.resize(GetWindowTextW(edit, value.data(), int(value.size())));
            dest = value;
            options.start_menu = IsDlgButtonChecked(window, start_id) == BST_CHECKED;
            options.desktop = IsDlgButtonChecked(window, desktop_id) == BST_CHECKED;
        }
        if (id == back_id) {
            if (wizard.step == Step::Folder && dest.is_absolute()) notice = existing_edition(dest);
            wizard.back();
        }
        else if (wizard.step == Step::Disc) wizard.validated(validate_disc(source));
        else if (wizard.step == Step::Folder) choose_target();
        else if (wizard.step == Step::Complete) {
            wizard.next();
            EndDialog(window, IsDlgButtonChecked(window, play_id) == BST_CHECKED ? IDOK : IDCANCEL);
            return;
        } else wizard.next();
        if (!wizard.error.empty()) throw std::runtime_error(wizard.error);
        show();
        if (wizard.step == Step::Installing) {
            worker = CreateThread(nullptr, 0, run, this, 0, nullptr);
            if (!worker) {
                wizard.complete("Cannot start installation. Restart setup.");
                show();
            }
        }
    }
};

INT_PTR CALLBACK setup_proc(HWND window, UINT message, WPARAM wp, LPARAM lp) {
    if (message == WM_INITDIALOG) SetWindowLongPtrW(window, DWLP_USER, lp);
    auto *s = reinterpret_cast<SetupDialog *>(GetWindowLongPtrW(window, DWLP_USER));
    if (!s) return FALSE;
    try {
        switch (message) {
        case WM_INITDIALOG: {
            s->window = window;
            SetWindowTextW(window, title);
            auto icon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
            SendMessageW(window, WM_SETICON, ICON_BIG, LPARAM(icon));
            SendMessageW(window, WM_SETICON, ICON_SMALL, LPARAM(icon));
            NONCLIENTMETRICSW metrics{};
            metrics.cbSize = sizeof metrics;
            SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof metrics, &metrics, 0);
            auto &font = metrics.lfMessageFont;
            GetObjectW(reinterpret_cast<HFONT>(SendMessageW(window, WM_GETFONT, 0, 0)), sizeof font, &font);
            font.lfWeight = FW_BOLD;
            s->bold = CreateFontIndirectW(&font);
            s->show();
            return FALSE;
        }
        case WM_DRAWITEM: {
            auto &item = *reinterpret_cast<DRAWITEMSTRUCT *>(lp);
            if (wp == logo_id) s->banner.draw(item.hDC, item.rcItem);
            else if (wp == header_id) {
                auto dc = item.hDC;
                auto r = item.rcItem;
                SetDCBrushColor(dc, RGB(0, 0, 128));
                FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
                SetTextColor(dc, RGB(255, 255, 255));
                SetBkMode(dc, TRANSPARENT);
                InflateRect(&r, -(r.bottom / 3), 0);
                DrawTextW(dc, title, -1, &r, DT_VCENTER | DT_SINGLELINE);
                DrawTextW(dc, widen(s->wizard.counter()).c_str(), -1, &r, DT_VCENTER | DT_SINGLELINE | DT_RIGHT);
            } else return FALSE;
            return TRUE;
        }
        case WM_CTLCOLORSTATIC: {
            int id = GetDlgCtrlID(reinterpret_cast<HWND>(lp));
            auto dc = reinterpret_cast<HDC>(wp);
            if (id == heading_id) SetTextColor(dc, RGB(0, 0, 128));
            if (id == version_id && s->notice.order)
                SetTextColor(dc, s->notice.order > 0 ? RGB(20, 112, 48) : RGB(180, 32, 32));
            SetBkColor(dc, GetSysColor(COLOR_BTNFACE));
            return reinterpret_cast<INT_PTR>(GetSysColorBrush(COLOR_BTNFACE));
        }
        case WM_CLOSE: s->command(IDCANCEL); return TRUE;
        case WM_COMMAND:
            if (HIWORD(wp) == BN_CLICKED) s->command(LOWORD(wp));
            return TRUE;
        case progress_message:
            SetDlgItemTextW(window, status_id, reinterpret_cast<LPCWSTR>(lp));
            SendDlgItemMessageW(window, bar_id, PBM_SETPOS, wp, 0);
            return TRUE;
        case complete_message:
            WaitForSingleObject(s->worker, INFINITE);
            s->wizard.complete(s->failure);
            s->show();
            return TRUE;
        }
    } catch (const std::exception &e) {
        SendMessageW(window, WM_SETREDRAW, TRUE, 0);
        MessageBoxW(window, widen(e.what()).c_str(), title, MB_OK | MB_ICONERROR);
        if (message != WM_COMMAND || !GetDlgItem(window, IDCANCEL)) EndDialog(window, -1);
        return TRUE;
    }
    return FALSE;
}

int run_win32_gui() {
    try {
        Apartment apartment;
        INITCOMMONCONTROLSEX controls{sizeof controls, ICC_PROGRESS_CLASS};
        if (FAILED(apartment.result) || !InitCommonControlsEx(&controls))
            throw std::runtime_error("Windows controls unavailable. Restart setup.");
        SetupDialog setup;
        detect_existing_install(setup.dest, setup.options, setup.notice);
        // DS_SETFONT lets the dialog manager scale every control in dialog units.
        struct alignas(DWORD) {
            DLGTEMPLATE dialog;
            WORD menu, window_class, caption, points;
            wchar_t face[16] = L"Segoe UI";
        } layout{};
        layout.points = 9;
        layout.dialog.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER | DS_SETFONT;
        layout.dialog.cx = Layout::width;
        layout.dialog.cy = Layout::height;
        auto result = DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &layout.dialog, nullptr,
                                              setup_proc, reinterpret_cast<LPARAM>(&setup));
        if (result == -1) throw std::runtime_error("Setup dialog unavailable. Restart setup.");
        if (!setup.wizard.error.empty() && setup.wizard.step == Step::Complete) return 1;
        auto directory = setup.dest / setup.wizard.edition;
        auto game = directory / L"dutyfree2000.exe";
        if (result == IDOK && reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", game.c_str(),
                nullptr, directory.c_str(), SW_SHOWNORMAL)) <= 32)
            throw std::runtime_error("Launch failed. Open dutyfree2000.exe in the edition folder.");
        return 0;
    } catch (const std::exception &e) {
        MessageBoxW(nullptr, widen(e.what()).c_str(), title, MB_OK | MB_ICONERROR);
        return 1;
    }
}

} // namespace
#endif

int wmain(int argc, wchar_t **argv) {
#ifdef DF_GUI_INSTALLER
    if (argc == 1) return run_win32_gui();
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
