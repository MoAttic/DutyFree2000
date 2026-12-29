// SPDX-License-Identifier: GPL-3.0-or-later
#include "extract_assets.h"
#include <array>
#include <cstring>
#include <stdexcept>

namespace dfs::intake {
namespace {
/** The font of the disc the screen writes in. */
constexpr const char *kFontTexture = "textures/misc/font07.qpm";
/** The sound of pageIn in front_mpg.c of the decompiled game: the sweep of a page that opens. */
constexpr uint32_t kSweepSound = 143;
/** The bytes of one row of the sound table and where the name of its file stands in it. */
constexpr uint32_t kSoundRowBytes = 36, kSoundFile = 4;

/** The addresses of one edition, from the symbol_addrs.txt of the decompiled game. */
struct Edition {
    std::string_view key;
    DiscAddresses at;
};
constexpr std::array<Edition, 3> kEditions = {{{"us-2.0", {0x003198a8, 0x0031e180}},
                                               {"us-1.1", {0x0030e0d0, 0x00312ec0}},
                                               {"eu", {0x00319c28, 0x0031e500}}}};

/** The device the program names before a file. The packs name their files without it. */
constexpr std::string_view kDevice = "host0:";

/** The name a pack holds a file of the program by. */
std::string pack_name(const std::string &named) {
    if (!named.starts_with(kDevice)) {
        throw std::runtime_error("The sound table names a file of no pack: " + named);
    }
    return named.substr(kDevice.size());
}
} // namespace

DiscAddresses disc_addresses(std::string_view edition) {
    for (const Edition &known : kEditions) {
        if (known.key == edition) {
            return known.at;
        }
    }
    throw std::runtime_error("No screen assets are known for the edition " + std::string(edition));
}

DiscAssets read_disc_assets(const DiscProgram &program, const DiscAddresses &addresses,
                            const df::level::TextureReader &textures, const PackFiles &files) {
    DiscAssets out;
    const auto tables = df::level::read_letter_tables(program.bytes, addresses.fonts);
    out.font.letters = tables[static_cast<size_t>(dfs::sys::MenuFace::Small)];
    out.font.sheet = df::level::read_picture(textures, kFontTexture);
    const auto field = program.bytes(addresses.sounds + kSweepSound * kSoundRowBytes + kSoundFile,
                                     sizeof(uint32_t));
    uint32_t name = 0;
    std::memcpy(&name, field.data(), sizeof name);
    out.whoosh = df::level::read_vag(files(pack_name(program.text(name))));
    return out;
}

} // namespace dfs::intake
