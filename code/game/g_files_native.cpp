// SPDX-License-Identifier: GPL-3.0-or-later
// The hooks on the files of the guest. Every model, texture and sound is read by its name: the
// guest asks fileSize how large it is, takes memory for it and lets fileLoadTo fill that. A file
// that the host brings is answered here, and the guest looks for every other one in the packs of
// the disc. It finds a pack by its path on the disc, which the host answers too.
#include "g_native.h"
#include "g_public.h"
#include <algorithm>
#include <cstring>
#include <string>
#include <utility>

namespace {
/** The most letters of a name in a pack of the disc. */
constexpr uint32_t kNameLetters = 48;
/** What every name starts with. The packs leave it out. */
constexpr std::string_view kNameStart = "host0:";
/** The most letters of a path on the disc. */
constexpr uint32_t kPathLetters = 64;
/** The words of a search result: the first sector and the size in bytes. */
constexpr uint32_t kPlaceWords = 2;

GameFileSource g_file_source;
GameDiscSearch g_disc_search;

/** A text of guest memory, cut at a number of letters. */
std::string text_in(const Call &call, uint32_t address, uint32_t letters) {
    std::string text;
    for (uint32_t i = 0; i < letters; ++i) {
        const auto letter = static_cast<char>(*call.memory<uint8_t>(address + i));
        if (letter == 0) {
            break;
        }
        text.push_back(letter);
    }
    return text;
}
} // namespace

void game_set_file_source(GameFileSource source) {
    g_file_source = std::move(source);
}

void game_set_disc_search(GameDiscSearch search) {
    g_disc_search = std::move(search);
}

/** The file of the host for a name in guest memory, or nothing when the host brings none. */
std::optional<std::span<const uint8_t>> Call::hostFile(uint32_t name) {
    if (!g_file_source || name == 0) {
        return std::nullopt;
    }
    const std::string text = text_in(*this, name, kNameStart.size() + kNameLetters);
    if (!text.starts_with(kNameStart)) {
        return std::nullopt;
    }
    return g_file_source(std::string_view(text).substr(kNameStart.size()));
}

/** Finds a file on the disc. The guest would read the sectors of the directory and walk them, and
 * an installed edition has no disc to read them from. */
void Call::sceeCdSearchFile() {
    if (!g_disc_search) {
        return runBody();
    }
    const GameDiscPlace place = g_disc_search(text_in(*this, arg(1), kPathLetters));
    auto *found = memory<uint32_t>(arg(0), kPlaceWords);
    found[0] = place.sector;
    found[1] = place.size;
    result(1);
}

/** Tells how many bytes a file needs. */
void Call::fileSize() {
    if (const auto file = hostFile(arg(0))) {
        return result(static_cast<uint32_t>(file->size()));
    }
    runBody();
}

/** Fills guest memory with a file and tells how many bytes it has. */
void Call::fileLoadTo() {
    const auto file = hostFile(arg(0));
    if (!file) {
        return runBody();
    }
    const auto size = static_cast<uint32_t>(file->size());
    const uint32_t bytes = std::min(size, arg(2));
    if (bytes > 0) {
        std::memcpy(memory<uint8_t>(arg(1), bytes), file->data(), bytes);
    }
    result(size);
}
