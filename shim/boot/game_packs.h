// SPDX-License-Identifier: GPL-3.0-or-later
// The packs of the game for the MoTech audit at start. TimeSplitters, the installed edition, is
// essential. Each mod of the player is optional. A file that nobody expects is never a fault, so
// mods that override a file and the files of other editions stay as they are.
#pragma once
#include "intake.h"
#include <filesystem>
#include <string>
#include <vector>

namespace dfs::boot {

/** Where the packs of one start lie and where a disc for them comes from. */
struct PackHome {
    std::vector<std::filesystem::path> folders; // May hold an edition, in the order of the search.
    dfs::intake::Request request;               // Its root is the data folder.
};

/** What the audit says about one start. */
struct PackStart {
    MoTechPackVerdict verdict = MOTECH_PACK_EXIT;
    std::filesystem::path folder; // The edition to boot, empty when none is installed.
    std::string boot;             // The program of that edition.
    std::vector<dfs::intake::Failure> failed;
    std::filesystem::path disc; // The disc this start read again, or empty.
    bool cancelled = false;     // The player closed the window while a disc was read.
};

/**
 * Audits every pack. A lost or broken file is read again from the disc of its edition when that disc
 * is there. With no disc the files decide alone. Nothing here deletes a file of the player.
 */
PackStart audit_packs(const PackHome &home);
/** Records that the player has the game, with the disc it came from when one was read. */
void remember_packs(const std::filesystem::path &root, const std::filesystem::path &disc);
/** The disc the last extraction read, or empty. */
std::filesystem::path remembered_disc(const std::filesystem::path &root);

} // namespace dfs::boot
