// SPDX-License-Identifier: GPL-3.0-or-later
// The hooks on the files of the guest. Every model, texture and sound is read by its name: the
// guest asks fileSize how large it is, takes memory for it and lets fileLoadTo fill that. A file
// that the host brings is answered here, and the guest looks for every other one in the packs of
// the disc. It finds a pack by its path on the disc, which the host answers too, in sceecd.
#include "g_file_native.h"
#include "g_cast.h"
#include "g_public.h"
#include <algorithm>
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
std::optional<std::span<const uint8_t>> host_file(const GuestCall &call, uint32_t name) {
    if (!g_file_source || name == 0) {
        return std::nullopt;
    }
    const std::string text = call.text(name, kNameStart.size() + kNameLetters);
    if (!text.starts_with(kNameStart)) {
        return std::nullopt;
    }
    return g_file_source(std::string_view(text).substr(kNameStart.size()));
}

/** Tells how many bytes a file needs. */
void FileUnit::fileSize() {
    if (const auto file = host_file(*this, arg(0))) {
        return result(static_cast<uint32_t>(file->size()));
    }
    runBody();
}

/** Fills guest memory with a file and tells how many bytes it has. */
void FileUnit::fileLoadTo() {
    const auto file = host_file(*this, arg(0));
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

/** Finds a file in the packs that lie in the memory of the guest. Character Select takes its voices
 *  from there. */
void FileUnit::fileGetMem() {
    if (const auto voice = cast_voice(*this, arg(0))) {
        return result(*voice);
    }
    runBody();
}
