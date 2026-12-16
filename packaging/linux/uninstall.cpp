// SPDX-License-Identifier: GPL-3.0-or-later
#include "../native/editions.h"
#include "../native/uninstall.h"
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include "launchers.h"
#include <cstdlib>
#include <iostream>

namespace fs = std::filesystem;

int main(int argc, char **argv) {
    bool yes = false, purge = false;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--yes") yes = true;
        else if (arg == "--purge-saves") purge = true;
        else {
            std::cerr << "Usage: uninstall-dutyfree2000 [--yes] [--purge-saves]\n";
            return arg == "--help" ? 0 : 2;
        }
    }
    if (!yes) {
        auto display = XOpenDisplay(nullptr);
        if (!display) {
            std::cerr << "Cannot open X11. Use --yes to uninstall without a dialog.\n";
            return 1;
        }
        auto screen = DefaultScreen(display);
        auto window = XCreateSimpleWindow(display, DefaultRootWindow(display), 0, 0, 380, 130,
                                          0, BlackPixel(display, screen), WhitePixel(display, screen));
        auto close = XInternAtom(display, "WM_DELETE_WINDOW", False);
        XSetWMProtocols(display, window, &close, 1);
        XStoreName(display, window, "Uninstall DutyFree2000");
        XSelectInput(display, window, ExposureMask | ButtonPressMask | KeyPressMask);
        XMapWindow(display, window);
        auto gc = DefaultGC(display, screen);
        auto label = [&](int x, int y, const std::string &text) {
            XDrawString(display, window, gc, x, y, text.c_str(), text.size());
        };
        bool confirmed = false;
        for (;;) {
            XEvent event;
            XNextEvent(display, &event);
            if (event.type == ClientMessage) break;
            if (event.type == KeyPress && XLookupKeysym(&event.xkey, 0) == XK_Escape) break;
            if (event.type == ButtonPress && event.xbutton.button == Button1) {
                int x = event.xbutton.x, y = event.xbutton.y;
                if (y >= 85 && y <= 115) {
                    if (x >= 250 && x <= 360) { confirmed = true; break; }
                    if (x >= 120 && x <= 230) break;
                }
                if (x >= 20 && x <= 220 && y >= 39 && y <= 65) purge = !purge;
            }
            XClearWindow(display, window);
            label(20, 24, "Remove DutyFree2000 and all extracted editions?");
            label(20, 55, purge ? "[x] Delete saves and settings" : "[ ] Delete saves and settings");
            XDrawRectangle(display, window, gc, 120, 85, 110, 30);
            XDrawRectangle(display, window, gc, 250, 85, 110, 30);
            label(155, 104, "Cancel");
            label(275, 104, "Uninstall");
        }
        XCloseDisplay(display);
        if (!confirmed) return 0;
    }
    try {
        auto exe = fs::canonical("/proc/self/exe");
        auto root = exe.parent_path();
        bool portable = fs::is_regular_file(root / "portable.txt");
        if (purge && !portable) {
            const char *xdg = std::getenv("XDG_DATA_HOME"), *home = std::getenv("HOME");
            fs::path data;
            if (xdg && *xdg) data = xdg;
            else if (home && *home) data = fs::path(home) / ".local/share";
            if (!data.is_absolute()) throw std::runtime_error("Set an absolute XDG_DATA_HOME.");
            // SDL_GetPrefPath in sys_video.cpp owns the profile outside the install tree.
            auto profile = data / "TimeSplitters" / "Recomp";
            if (installer::directory(profile)) {
                fs::remove(profile / "settings.json");
                installer::remove_empty(profile);
            }
        }
        if (!portable && (std::getenv("XDG_DATA_HOME") || std::getenv("HOME")))
            for (const auto &edition : installer::versions) launcher::update(root / edition.key, false, false);
        installer::remove_install(root, installer::versions, purge);
        fs::remove(exe);
        installer::remove_empty(root);
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "Uninstall failed: " << e.what() << '\n';
        return 1;
    }
}
