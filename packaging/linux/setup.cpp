// SPDX-License-Identifier: GPL-3.0-or-later
#include "../native/setup.h"
#include "zenity.h"
#include "launchers.h"
#include <iostream>
#include <sys/stat.h>
#include <unistd.h>

using namespace installer;

#ifdef DF_GUI_INSTALLER
namespace {

constexpr auto title_file = "dutyfree2000-title.png";

void write_title(const fs::path &root) {
    fs::create_directories(root);
    auto icon = output(root / title_file);
    icon.write(_binary_dutyfree2000_title_png_start, title_size);
    icon.close();
}

std::string markup(const std::string &s) {
    std::string text;
    for (char c : s) {
        if (c == '&') text += "&amp;";
        else if (c == '<') text += "&lt;";
        else if (c == '>') text += "&gt;";
        else text += c;
    }
    return text;
}

struct LinuxSetup : Setup {
    bool menu = true, desktop = false;
    std::string artwork;

    std::string comparison() const {
        if (notice.text.empty()) return {};
        if (!notice.order) return "\n" + notice.text;
        auto color = notice.order > 0 ? "#147030" : "#b42020";
        return std::string("\n<span foreground='") + color + "'>" + notice.text + "</span>";
    }

    std::string title() const { return "--title=DutyFree2000 Setup    " + wizard.counter(); }

    void install_files() {
        ZenityProgress bar(title());
        auto progress = [&](int value, const std::string &text) { bar.update(value, text); };
        auto key = install(source, dest, wizard.upgrade, progress, wizard.edition);
        progress(91, "Writing uninstall-dutyfree2000");
        write_bundled_files(dest);
        write_title(dest);
        progress(96, "Registering launchers");
        launcher::update(dest / key, menu, desktop);
        progress(100, "Setup is complete");
        wizard.complete({});
    }

    void page() {
        if (wizard.step == Step::Installing) return install_files();
        auto folder = markup(installer::display_path(dest.string(), 76));
        auto edition = markup(edition_name());
        std::vector<std::string> args{"--window-icon=" + artwork, title(), "--width=510", "--ok-label=" + wizard.action()};
        if (wizard.can_back()) args.push_back("--extra-button=Back");
        auto question = [&](const std::string &text) {
            args.insert(args.end(), {"--question", "--text=" + text});
        };
        switch (wizard.step) {
        case Step::Disc:
            question("Choose a TimeSplitters ISO, BIN or CHD.\nUSA v2.00, USA v1.10 and Europe are supported.\n\n" +
                     (source.empty() ? "No image selected" : markup(installer::display_path(source.string(), 76))));
            args.insert(args.end(), {"--extra-button=Browse", "--extra-button=Clear"});
            break;
        case Step::Welcome:
            question("<b>Welcome to DutyFree2000</b>\n" + edition + comparison());
            args.push_back("--icon=" + artwork);
            break;
        case Step::Folder:
            args.insert(args.end(), {"--list", "--checklist", "--extra-button=Browse",
                "--text=Install folder\n" + folder, "--column=Create", "--column=Shortcut", "--column=Value",
                "--hide-column=3", "--print-column=3", menu ? "TRUE" : "FALSE", "Applications menu", "menu",
                desktop ? "TRUE" : "FALSE", "Desktop", "desktop"});
            break;
        case Step::Upgrade:
            question("Upgrade DutyFree2000 in this folder?\n" + folder +
                     "\nYour saves and settings will stay intact.\n" + comparison());
            break;
        case Step::Ready:
            question("Ready to " + std::string(wizard.upgrade ? "upgrade" : "install") + " DutyFree2000\n" +
                     edition + "\n" + folder + "\nApplications menu: " + (menu ? "Yes" : "No") +
                     "\nDesktop: " + (desktop ? "Yes" : "No") +
                     "\nSetup will place uninstall-dutyfree2000 in the install folder.");
            break;
        case Step::Complete:
            args.insert(args.end(), {"--list", "--checklist", "--text=Setup is complete\n" + folder,
                "--column=Play", "--column=Action", "TRUE", "Play DutyFree2000 now"});
            break;
        case Step::Installing: return;
        }
        std::string response;
        int status = run_zenity(args, &response);
        if (status == 127 || status < 0) throw std::runtime_error("Zenity unavailable. Install Zenity and retry.");
        if (response == "Back") {
            if (wizard.step == Step::Folder)
                notice = installer::detect(dest, versions, "dutyfree2000", DF_INSTALLER_VERSION);
            return wizard.back();
        }
        if (response == "Clear") {
            source.clear();
            return;
        }
        if (response == "Browse" || (!status && wizard.step == Step::Disc && source.empty())) {
            bool disc = wizard.step == Step::Disc;
            std::vector<std::string> picker{"--window-icon=" + artwork, title(), "--file-selection"};
            if (disc) picker.push_back("--file-filter=Disc images | *.iso *.bin *.chd *.ISO *.BIN *.CHD");
            else picker.insert(picker.end(), {"--directory", "--filename=" + dest.string() + "/"});
            std::string selected;
            if (!run_zenity(picker, &selected) && !selected.empty()) (disc ? source : dest) = selected;
            return;
        }
        if (wizard.step == Step::Complete) {
            wizard.next();
            if (!status && !response.empty()) {
                auto game = dest / wizard.edition / "dutyfree2000";
                execl(game.c_str(), game.c_str(), static_cast<char *>(nullptr));
                throw std::runtime_error("Launch failed. Open dutyfree2000 from the edition folder.");
            }
        } else if (status) wizard.cancel();
        else if (wizard.step == Step::Disc) wizard.validated(validate_disc(source));
        else if (wizard.step == Step::Folder) {
            menu = response.find("menu") != std::string::npos;
            desktop = response.find("desktop") != std::string::npos;
            choose_target();
            if (!wizard.error.empty()) throw std::runtime_error(wizard.error);
        } else wizard.next();
    }
};

int run_linux_gui() {
    LinuxSetup setup;
    try {
        setup.dest = launcher::data_home() / "dutyfree2000";
        write_title(setup.dest);
        setup.artwork = (setup.dest / title_file).string();
        setup.notice = installer::detect(setup.dest, versions, "dutyfree2000", DF_INSTALLER_VERSION);
        while (setup.wizard.result == installer::Result::Running) {
            try {
                setup.page();
            } catch (const std::exception &e) {
                bool retry = setup.wizard.step == Step::Disc || setup.wizard.step == Step::Folder;
                setup.wizard.complete(e.what());
                if (run_zenity({"--error", "--no-markup", setup.title(), "--text=" + std::string(e.what())}) || !retry)
                    throw;
            }
        }
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

} // namespace
#endif

int main(int argc, char **argv) {
#ifdef DF_GUI_INSTALLER
    if (argc == 1) return run_linux_gui();
#endif
    if (argc != 3) return 2;
    try {
#ifdef DF_GUI_INSTALLER
        write_title(argv[2]);
#endif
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
