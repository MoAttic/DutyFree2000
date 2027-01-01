// SPDX-License-Identifier: GPL-3.0-or-later
// The disc intake of the Android game. The player picks a disc image in the system file picker, the
// kit copies it unread, and the game checks and extracts it as the desktop intake does.
#pragma once
#include "intake.h"
#include <filesystem>
#include <functional>
extern "C" {
#include <shimmy/pick_file.h>
}
#include <string>

namespace dfs::android {

/** What the intake asks of the phone. */
struct Phone {
    std::function<ShimmyPickFileOpen(const std::string &destination)> open_picker;
    std::function<ShimmyPickFileState()> picker_state;
    std::function<void()> wait; // Pauses between two looks at the picker.
    std::function<void(const std::string &)> say;
    std::function<void()> wait_press; // Returns once the player pressed a button or left.
};

/** Where the picked disc is copied to, under the files folder of the app. */
inline constexpr const char *kPickedDisc = "media/disc.bin";

/**
 * Runs the start of the game with the phone at hand for the disc intake: it opens the picker for a
 * disc where none is copied, and shows what the audit found. The copy of a picked disc stays.
 */
int launch(const std::filesystem::path &files, const Phone &phone,
           const std::function<int()> &start);

} // namespace dfs::android
