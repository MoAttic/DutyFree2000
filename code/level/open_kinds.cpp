// SPDX-License-Identifier: GPL-3.0-or-later
#include "open_kinds.h"
#include "png.h"
#include "qpm.h"
#include "sound_wav.h"
#include "texture_png.h"
#include <array>
#include <charconv>
#include <stdexcept>

namespace df::level {
namespace {
/** The notes of a texture: direct, or indexed and the count of its levels. */
constexpr std::string_view kDirect = "direct", kIndexed = "indexed ";

/** The picture of a texture. */
OpenFile open_texture(std::span<const uint8_t> disc) {
    const qpm::Texture texture = qpm::parse(disc);
    const TextureKind kind = kind_of(texture);
    return {png::encode(picture_of(texture)),
            kind.indexed ? std::string(kIndexed) + std::to_string(kind.levels)
                         : std::string(kDirect)};
}

/** The texture of a picture. */
std::vector<uint8_t> close_texture(std::span<const uint8_t> open, std::string_view note) {
    TextureKind kind;
    if (note != kDirect) {
        const bool indexed = note.starts_with(kIndexed);
        const std::string_view digits = indexed ? note.substr(kIndexed.size()) : note;
        const char *const end = digits.data() + digits.size();
        const auto read = std::from_chars(digits.data(), end, kind.levels);
        if (!indexed || read.ec != std::errc{} || read.ptr != end) {
            throw std::runtime_error("The note of the texture is unknown");
        }
        kind.indexed = true;
    }
    return qpm_of(png::decode(open), kind);
}

/** The WAV file of a sound. */
OpenFile open_sound(std::span<const uint8_t> disc) {
    return {write_wav(read_vag(disc)), {}};
}

/** The sound of a WAV file. */
std::vector<uint8_t> close_sound(std::span<const uint8_t> open, std::string_view) {
    return write_vag(read_wav(open));
}

constexpr std::array kKinds = {
    OpenKind{"textures/", ".qpm", "textures/", ".png", open_texture, close_texture},
    OpenKind{"sfx/", ".vag", "audio/sfx/", ".wav", open_sound, close_sound}};
} // namespace

std::span<const OpenKind> open_kinds() {
    return kKinds;
}

} // namespace df::level
