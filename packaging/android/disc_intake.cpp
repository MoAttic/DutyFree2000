// SPDX-License-Identifier: GPL-3.0-or-later
#include "disc_intake.h"
#include "host.h"
#include <stdexcept>

namespace {
namespace fs = std::filesystem;

/** The share of the extraction between two progress messages. */
constexpr int kProgressStep = 25;

/** The intake that runs. The hooks of dfs::intake take no argument for it. */
struct Intake {
    const dfs::android::Phone &phone;
    fs::path files;
    int next_percent = 0;
};
Intake *running = nullptr;
} // namespace

namespace dfs::intake {
std::optional<fs::path> pick_disc() {
    const auto &phone = running->phone;
    phone.say("Select your TimeSplitters disc image (.iso, .bin or .chd).");
    const ShimmyPickFileOpen opened = phone.open_picker(dfs::android::kPickedDisc);
    if (opened != SHIMMY_PICK_FILE_OPENED && opened != SHIMMY_PICK_FILE_BUSY) {
        throw std::runtime_error("Cannot open the file picker.");
    }
    ShimmyPickFileState state = phone.picker_state();
    while (state == SHIMMY_PICK_FILE_PENDING) {
        phone.wait();
        state = phone.picker_state();
    }
    if (state == SHIMMY_PICK_FILE_CANCELLED) {
        return std::nullopt;
    }
    if (state != SHIMMY_PICK_FILE_COPIED) {
        throw std::runtime_error("Cannot copy the picked file. Free some storage and try again.");
    }
    return running->files / dfs::android::kPickedDisc;
}

/** The copy of the picked disc stays, so one that is not there is picked again. */
std::optional<fs::path> fetch_disc() {
    try {
        return pick_disc();
    } catch (const std::exception &e) {
        show_error(e.what());
        return std::nullopt;
    }
}

/** A phone has no window while the disc is taken in, so it is told in messages instead. */
bool begin_screen(const fs::path &, const std::string &, const Failure *lost) {
    if (lost) {
        for (const auto &line : describe(*lost)) {
            running->phone.say(line);
        }
    }
    return true;
}

bool show_progress(const installer::Report &report) {
    const int percent = static_cast<int>(report.fraction * 100);
    if (percent >= running->next_percent) {
        const char *verb =
            report.activity == installer::Activity::Writing ? "Writing " : "Unpacking ";
        running->phone.say(verb + report.file + " " + std::to_string(percent) + "%");
        running->next_percent = percent - percent % kProgressStep + kProgressStep;
    }
    return true;
}

bool finish_screen(const installer::Extracted &, double) {
    return true;
}

void close_progress() {}

void show_error(const std::string &message) {
    running->phone.say(message);
}

bool show_failures(const std::vector<Failure> &failed) {
    bool goes_on = true;
    for (const Failure &failure : failed) {
        goes_on = goes_on && !failure.essential;
        for (const auto &line : describe(failure)) {
            running->phone.say(line);
        }
    }
    running->phone.say(goes_on ? "Press any button to continue" : "Press any button to exit");
    running->phone.wait_press();
    return goes_on;
}
} // namespace dfs::intake

namespace dfs::android {
int launch(const fs::path &files, const Phone &phone, const std::function<int()> &start) {
    Intake intake{phone, files};
    running = &intake;
    const int status = start();
    running = nullptr;
    return status;
}
} // namespace dfs::android
