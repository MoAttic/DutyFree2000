// SPDX-License-Identifier: GPL-3.0-or-later
// The memory cards of the player. A card is an image file in the format of a PS2 memory card, so
// the saves of other tools open here and the other way round.
#pragma once
#include "sys_mc_card.h"
#include <cstdint>
#include <filesystem>
#include <string>

namespace dfs::sys::save {
/** What a card command answers instead of a count, a handle or a position. The card format has
 *  more of them, which the game treats as a failure like any other. */
enum Error : int { kFull = -3, kMissing = -4, kNoCard = -10 };

/** The flag of open that makes a folder and opens nothing. */
inline constexpr unsigned kMakeFolder = 0x40;

/** The facts that decide where the card images live. */
struct FolderInputs {
    const char *explicit_dir = nullptr;
    const char *local_app_data = nullptr;
    bool is_windows = false;
    std::filesystem::path portable_dir = {};
    const char *xdg_data_home = nullptr;
    const char *home = nullptr;
};

/**
 * Finds the card folder. Explicit overrides win, then portable.txt beside the binary, then
 * LOCALAPPDATA/DutyFree2000/memcards on Windows, then XDG_DATA_HOME/dutyfree2000/memcards on Linux.
 */
std::filesystem::path folder(const FolderInputs &inputs);
/** Takes both cards out, finds the folder again and puts in its first card. False when a card
 *  cannot be written or read. */
bool open_folder(const char *override_dir);
/** Puts in or takes out each of the two cards and tells whether the change worked. */
bool insert(bool first, bool second);

/** The card in a slot of a port, or null for none. The host has no multitap for cards, so only the
 *  first slot of a port can hold one. */
mc::Card *card(uint32_t port, uint32_t slot);
/** The card that an open file is on. A card that has left knows none of its files any more. */
mc::Card &card_of(int file);
/** Opens a file, or makes a folder. Gives a handle that names its card, zero for a folder or an
 *  error. */
int open(uint32_t port, uint32_t slot, const std::string &path, unsigned flags);
} // namespace dfs::sys::save
