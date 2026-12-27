// SPDX-License-Identifier: GPL-3.0-or-later
// The disc intake of the Android game. The player picks a disc image in the system file picker, the
// kit copies it unread, and the game checks and extracts it as the desktop intake does.
#pragma once
#include "intake.h"
#include <filesystem>
#include <functional>
#include <string>
#ifdef __ANDROID__
#include <jni.h>
#endif
// The kit header declares its C functions with no extern "C" of its own.
extern "C" {
#include <shimmy/pick_file.h>
}

namespace dfs::android {

/** What the intake asks of the phone. */
struct Phone {
    std::function<ShimmyPickFileOpen(const std::string &destination)> open_picker;
    std::function<ShimmyPickFileState()> picker_state;
    std::function<void()> wait; // Pauses between two looks at the picker.
    std::function<void(const std::string &)> say;
};

/** Where the picked disc is copied to, under the files folder of the app. */
inline constexpr const char *kPickedDisc = "media/disc.bin";

/** Extracts a disc image that is already copied, else the one the player picks, into
 *  files/packs/<edition>. The copy is removed after the extraction ran. */
dfs::intake::Result take_in_disc(const std::filesystem::path &files, const Phone &phone);

} // namespace dfs::android
