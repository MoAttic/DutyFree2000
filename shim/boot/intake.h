// SPDX-License-Identifier: GPL-3.0-or-later
// The game data intake of the standalone game: it finds a disc image, or asks the player for one,
// and extracts it into the data folder. Saves and settings stay.
#pragma once
#include "install.h"
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace dfs::intake {

/** What one intake works from. */
struct Request {
    std::filesystem::path root; // The data folder. Editions extract into root/packs/<edition>.
    std::filesystem::path disc; // The disc image the player named, or empty.
    std::vector<std::filesystem::path> scan_dirs; // Folders searched for an image after the root.
    bool display = false;                         // Whether a window may be shown.
};

/** How an intake ended. */
enum class Status { Extracted, Cancelled, NoMedia, Failed };

/** The end of an intake, with the extracted folder or the reason it failed. */
struct Result {
    Status status = Status::NoMedia;
    std::filesystem::path folder;
    std::string error;
};

/** Extracts the named disc, else the first disc found, else the disc the player picks. */
Result run(const Request &request);

/** Asks the player for a disc image. Empty when they cancel. Throws when no window opens. */
std::optional<std::filesystem::path> pick_disc();
/**
 * Shows the extraction screen for a disc of an edition: it finds the fonts of the game on the disc,
 * waits and swaps to them. False when the player closed the window. Throws when no window opens or
 * the disc holds no font.
 */
bool begin_screen(const std::filesystem::path &disc, const std::string &edition);
/** Shows how far the extraction is. False when the player closed the window. */
bool show_progress(const installer::Report &report);
/**
 * Shows that the extraction is done and waits for a press, then removes the screen at once. False when
 * the player closed the window.
 */
bool finish_screen(const installer::Extracted &made, double seconds);
/** Closes the extraction screen. */
void close_progress();
/** Tells the player why the last step failed. */
void show_error(const std::string &message);

} // namespace dfs::intake
