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

bool show_progress(int percent, const std::string &step) {
    if (percent >= running->next_percent) {
        running->phone.say(step + " " + std::to_string(percent) + "%");
        running->next_percent = percent - percent % kProgressStep + kProgressStep;
    }
    return true;
}

void close_progress() {}

void show_error(const std::string &message) {
    running->phone.say(message);
}
} // namespace dfs::intake

namespace dfs::android {
dfs::intake::Result take_in_disc(const fs::path &files, const Phone &phone) {
    Intake intake{phone, files};
    running = &intake;
    const fs::path copy = files / kPickedDisc;
    const dfs::intake::Result result = dfs::intake::run({files, {}, {copy.parent_path()}, true});
    running = nullptr;
    if (result.status == dfs::intake::Status::NoMedia && !result.error.empty()) {
        phone.say(result.error);
    }
    if (result.status == dfs::intake::Status::Extracted ||
        result.status == dfs::intake::Status::Failed) {
        df::host::remove_all(copy);
    }
    return result;
}
} // namespace dfs::android
