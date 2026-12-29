// SPDX-License-Identifier: GPL-3.0-or-later
// What the extraction screen takes from the disc of the player before the extraction starts: the
// font of the game and the sound of a page sweep. Neither leaves the memory of the program.
#pragma once
#include "extract_view.h"
#include "level/sound_wav.h"
#include "level/texture_reader.h"
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace dfs::intake {

/** Where the program of an edition keeps its font table and its sound table. */
struct DiscAddresses {
    uint32_t fonts = 0, sounds = 0;
};

/** The addresses of an edition. Throws std::runtime_error for an edition the game does not have. */
DiscAddresses disc_addresses(std::string_view edition);

/** The program of the disc, read by guest address. */
struct DiscProgram {
    df::level::ProgramReader bytes;
    /** The zero ended text at an address. */
    std::function<std::string(uint32_t address)> text;
};

/** The bytes of a file of the packs by its name. Throws when no pack holds it. */
using PackFiles = std::function<std::vector<uint8_t>(const std::string &name)>;

/** What the screen takes from the disc. */
struct DiscAssets {
    GameFont font;
    df::level::Sound whoosh;
};

/**
 * Reads font07 and the sound the game plays when a page opens. Throws std::runtime_error when the
 * disc holds neither.
 */
DiscAssets read_disc_assets(const DiscProgram &program, const DiscAddresses &addresses,
                            const df::level::TextureReader &textures, const PackFiles &files);

} // namespace dfs::intake
