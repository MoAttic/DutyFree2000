// SPDX-License-Identifier: GPL-3.0-or-later
// The hooks on the files of the guest. Every model, texture and sound is read by its name: the
// guest asks fileSize how large it is, takes memory for it and lets fileLoadTo fill that. A file
// that the host brings is answered here, and the guest looks for every other one on the disc.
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

GameFileSource g_file_source;
} // namespace

void game_set_file_source(GameFileSource source) {
    g_file_source = std::move(source);
}

/** The file of the host for a name in guest memory, or nothing when the host brings none. */
std::optional<std::span<const uint8_t>> Call::hostFile(uint32_t name) {
    if (!g_file_source || name == 0) {
        return std::nullopt;
    }
    std::string text;
    for (uint32_t i = 0; i < kNameStart.size() + kNameLetters; ++i) {
        const auto letter = static_cast<char>(*memory<uint8_t>(name + i));
        if (letter == 0) {
            break;
        }
        text.push_back(letter);
    }
    if (!text.starts_with(kNameStart)) {
        return std::nullopt;
    }
    return g_file_source(std::string_view(text).substr(kNameStart.size()));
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
