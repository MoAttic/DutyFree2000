// SPDX-License-Identifier: GPL-3.0-or-later
#include "open_kinds.h"
#include "anim_glb.h"
#include "misc_records.h"
#include "png.h"
#include "qpm.h"
#include "shape_glb.h"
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
        const std::string digits(indexed ? note.substr(kIndexed.size()) : note);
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

/** The notes of a file with geometry, which name its layout. */
constexpr std::string_view kModel = "model", kLevel = "level";

/** The glb file of an object file. */
OpenFile open_model(std::span<const uint8_t> disc) {
    return {open_shapes(disc, kModel, model_shapes), std::string(kModel)};
}

/** The glb file of a level. */
OpenFile open_level(std::span<const uint8_t> disc) {
    return {open_shapes(disc, kLevel, level_shapes), std::string(kLevel)};
}

/** The glb file of a tile of the map maker, which is a level, or of the small model of one. */
OpenFile open_tile(std::span<const uint8_t> disc) {
    return holds_level(disc) ? open_level(disc) : open_model(disc);
}

/** The object file, the level or the tile of a glb file. */
std::vector<uint8_t> close_geometry(std::span<const uint8_t> open, std::string_view note) {
    if (note != kModel && note != kLevel) {
        throw std::runtime_error("The note of the model is unknown");
    }
    return close_shapes(open, note, note == kModel ? model_shapes : level_shapes);
}

/** The glb file of an animation. The note is the size of the disc file, which a new one keeps. */
OpenFile open_moves(std::span<const uint8_t> disc) {
    return {open_animation(disc), std::to_string(disc.size())};
}

/** The animation of a glb file. */
std::vector<uint8_t> close_moves(std::span<const uint8_t> open, std::string_view note) {
    size_t size = 0;
    const char *const end = note.data() + note.size();
    const auto read = std::from_chars(note.data(), end, size);
    if (read.ec != std::errc{} || read.ptr != end) {
        throw std::runtime_error("The note of the animation is unknown");
    }
    return close_animation(open, size);
}

/** The open file of records, which needs no note. */
template <std::vector<uint8_t> (*Open)(std::span<const uint8_t>)>
OpenFile open_records(std::span<const uint8_t> disc) {
    return {Open(disc), {}};
}

/** The records of such an open file. */
template <std::vector<uint8_t> (*Close)(std::span<const uint8_t>)>
std::vector<uint8_t> close_records(std::span<const uint8_t> open, std::string_view) {
    return Close(open);
}

/** How the files with geometry, movement or records end on the disc and in the pack. */
constexpr std::string_view kRaw = ".raw", kGlb = ".glb", kJson = ".json";

constexpr std::array kKinds = {
    OpenKind{"textures/", ".qpm", "textures/", ".png", open_texture, close_texture},
    OpenKind{"sfx/", ".vag", "audio/sfx/", ".wav", open_sound, close_sound},
    OpenKind{"ob/tile", kRaw, "models/tile", kGlb, open_tile, close_geometry},
    OpenKind{"ob/", kRaw, "models/", kGlb, open_model, close_geometry},
    OpenKind{"front/", kRaw, "models/front/", kGlb, open_model, close_geometry},
    OpenKind{"anim/", kRaw, "models/anim/", kGlb, open_moves, close_moves},
    OpenKind{"bg/level", kRaw, "levels/level", kGlb, open_level, close_geometry},
    OpenKind{"pad/", kRaw, "defs/pads/", kJson, open_records<open_pads>, close_records<close_pads>},
    OpenKind{"propsetup/", kRaw, "defs/props/", kJson, open_records<open_props>,
             close_records<close_props>},
    OpenKind{"game/", kRaw, "defs/game/", kJson, open_records<open_demo>,
             close_records<close_demo>},
    OpenKind{"mapmaker/", ".dat", "defs/maps/", kJson, open_records<open_map>,
             close_records<close_map>},
    OpenKind{"mcard/", ".ico", "defs/icons/", kJson, open_records<open_icon>,
             close_records<close_icon>}};
} // namespace

std::span<const OpenKind> open_kinds() {
    return kKinds;
}

} // namespace df::level
