// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_sceecd_native.h"
extern "C" {
#include "g_menu.h"
}
#include "g_public.h"
#include <stdexcept>
#include <utility>

namespace {
/** Record offsets, sizes and limits of util/sceecd.c. */
constexpr int kSectorBase = 16;
constexpr int kSectorBytes = 2048;
constexpr int kSectorCount = 12;

/** The most letters of a path on the disc. */
constexpr uint32_t kPathLetters = 64;

/** The words of a search result: the first sector and the size in bytes. */
constexpr uint32_t kPlaceWords = 2;

GameDiscSearch g_disc_search;
} // namespace

/** Reads one big endian word from the load buffer sector. */
void SceecdUnit::makeInt() {
    auto sector = arg(0) - kSectorBase;
    if (sector >= kSectorCount) {
        return result(-1);
    }
    result(dfs_sectorWord(
        memory<uint8_t>(globals.loadbuf + kSectorBytes * sector + arg(1), kWordBytes)));
}

void game_set_disc_search(GameDiscSearch search) {
    g_disc_search = std::move(search);
}

GameDiscPlace disc_place(const std::string &path) {
    if (!g_disc_search) {
        throw std::runtime_error("No disc is open to find " + path);
    }
    return g_disc_search(path);
}

/** Finds a file on the disc. The guest would read the sectors of the directory and walk them, and
 * an installed edition has no disc to read them from. */
void SceecdUnit::sceeCdSearchFile() {
    if (!g_disc_search) {
        return runBody();
    }
    const GameDiscPlace place = g_disc_search(text(arg(1), kPathLetters));
    auto *found = memory<uint32_t>(arg(0), kPlaceWords);
    found[0] = place.sector;
    found[1] = place.size;
    result(1);
}
