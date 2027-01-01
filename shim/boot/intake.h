// SPDX-License-Identifier: GPL-3.0-or-later
// The game data intake of the standalone game: it finds a disc image, or asks the player for one,
// and extracts it into the data folder. Saves, settings and the files a player added stay. A disc
// image of the player is only read: nothing here deletes, moves or changes one.
#pragma once
#include "install.h"
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>
extern "C" {
#include <motech/pack_audit.h>
}

namespace dfs::intake {

/** What one intake works from. */
struct Request {
    std::filesystem::path root; // The data folder. Editions extract into root/packs/<edition>.
    std::filesystem::path disc; // The disc image the player named, or empty.
    std::vector<std::filesystem::path> scan_dirs; // Folders searched for an image after the root.
    bool display = false;                         // Whether a window may be shown.
    std::filesystem::path remembered;             // The disc the last extraction read, or empty.
    bool pick_after_failure = false; // Ask for another disc when a found one does not extract.
};

/** How an intake ended. */
enum class Status { Extracted, Cancelled, NoMedia, Failed };

/** The end of an intake, with the extracted folder and disc or the reason it failed. */
struct Result {
    Status status = Status::NoMedia;
    std::filesystem::path folder;
    std::string error;
    std::filesystem::path disc;
};

/** A pack that did not load, as the audit judged it. */
struct Failure {
    std::string pack; // The name a screen shows.
    MoTechPackResult result{};
    bool essential = false;
};

/** Tells whether a file of the installed edition, by its path below the edition, is sound. */
using Sound = std::function<bool(const std::filesystem::path &)>;

/** Extracts the named disc, else the first disc found, else the disc the player picks. */
Result run(const Request &request);
/**
 * The disc of an edition that is there without asking: the named one, the remembered one or one in a
 * scanned folder. An empty edition takes a disc of any.
 */
std::optional<std::filesystem::path> find_disc(const Request &request, const std::string &edition);
/**
 * Reads a disc again for the files an installed edition lost. Only a file that is missing or not
 * sound is written, so what a player or another release added stays.
 */
Result repair(const Request &request, const std::filesystem::path &disc,
              const std::filesystem::path &folder, const Sound &sound, const Failure &lost);
/** The lines that tell what a failed pack lacks, such as for a log or a message. */
std::vector<std::string> describe(const Failure &failure);

/** Asks the player for a disc image. Empty when they cancel. Throws when no window opens. */
std::optional<std::filesystem::path> pick_disc();
/**
 * Asks for the disc of a lost pack where the player has no folder to put it in. Empty where they
 * have one, as on a desktop, or when they cancel.
 */
std::optional<std::filesystem::path> fetch_disc();
/**
 * Shows the extraction screen for a disc of an edition: it finds the fonts of the game on the disc,
 * waits and swaps to them. lost names the pack that is extracted again, or is null. False when the
 * player closed the window. Throws when no window opens or the disc holds no font.
 */
bool begin_screen(const std::filesystem::path &disc, const std::string &edition,
                  const Failure *lost);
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
/**
 * Shows the packs that did not load and waits for a press. True when the game goes on without them,
 * false when it ends: an essential pack failed or the player closed the window.
 */
bool show_failures(const std::vector<Failure> &failed);

} // namespace dfs::intake
