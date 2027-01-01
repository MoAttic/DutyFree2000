// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <filesystem>
#include <iterator>
#include <string>
#include <string_view>

namespace installer {
namespace fs = std::filesystem;
inline constexpr const char *saves[] = {"memcards", "options.cfg", "settings.json", "video.cfg",
                                        "mods",     "settings",    "user"};

/** The extensions of the disc and ROM images a player may own. */
inline constexpr std::string_view image_extensions[] = {
    ".iso", ".bin", ".chd", ".cue", ".gdi", ".img", ".cso", ".gcm", ".rvz", ".wbfs", ".pbp",
    ".z64", ".n64", ".v64", ".nes", ".sfc", ".smc", ".gb",  ".gbc", ".gba", ".nds",  ".gen"};

/**
 * Tells whether a .bin file is one the setup made from the disc: the copy of the disc that an
 * earlier release put in an edition folder, or a lighting cache of its levels.
 */
inline bool made_by_setup(const fs::path &relative) {
    auto part = relative.begin();
    if (part == relative.end() || *part != "packs" || ++part == relative.end()) {
        return false;
    }
    fs::path below;
    while (++part != relative.end()) {
        below /= *part;
    }
    const bool copy = below == "disc.bin" || below == ".repair/disc.bin";
    const bool cache =
        below.parent_path() == "levels" && below.filename().string().starts_with("level");
    return copy || cache;
}

/**
 * Tells whether a file below a folder the uninstaller removes is a disc or ROM image of the player.
 * Such a file stays under every uninstall choice, since it is never deleted. The program descriptor
 * hands this to the uninstaller, which passes no user data.
 */
inline bool is_player_image(const char *relative, void * /*userdata*/) {
    const fs::path path(relative);
    std::string extension = path.extension().string();
    for (char &c : extension) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    const bool image = std::find(std::begin(image_extensions), std::end(image_extensions),
                                 extension) != std::end(image_extensions);
    return image && !(extension == ".bin" && made_by_setup(path));
}

} // namespace installer
