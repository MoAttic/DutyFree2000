// SPDX-License-Identifier: GPL-3.0-or-later
#include "game_menu_art.h"
#include "df_menu_pictures.inc"
#include "iop/cd.h"
#include "level/cloud_textures.h"
#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
constexpr size_t kSectorBytes = 2048;
constexpr const char *kNoDisc =
    "The menus need the TimeSplitters disc. The disc that is mounted has no PAK/MISC.PAK";

/** A file of the disc or of the mod in use: where it starts and how long it is. */
struct DiscFile {
    uint32_t start = 0;
    uint32_t size = 0;
};

/** Finds a file. A mod answers before the disc. */
std::optional<DiscFile> find(const std::string &path) {
    DiscFile out;
    if (!cd_find_file(path.c_str(), &out.size, &out.start, nullptr)) {
        return std::nullopt;
    }
    return out;
}

/** A byte range of a file. */
std::vector<uint8_t> read_range(const DiscFile &file, size_t offset, size_t size) {
    const size_t skip = offset % kSectorBytes;
    const size_t sectors = (skip + size + kSectorBytes - 1) / kSectorBytes;
    std::vector<uint8_t> raw(sectors * kSectorBytes);
    const auto lsn = static_cast<uint32_t>(file.start + offset / kSectorBytes);
    if (cd_read_sectors(lsn, static_cast<uint32_t>(sectors), raw.data()) != sectors) {
        throw std::runtime_error("The disc ends inside a file of the menus");
    }
    return {raw.begin() + static_cast<std::ptrdiff_t>(skip),
            raw.begin() + static_cast<std::ptrdiff_t>(skip + size)};
}

/** The whole of a loose file, which only a mod or a disc folder has, or nothing. */
std::optional<std::vector<uint8_t>> loose_file(const std::string &path) {
    const auto file = find(path);
    if (!file) {
        return std::nullopt;
    }
    if (file->size > df::level::kMaxTextureBytes) {
        throw std::runtime_error("Too large: " + path);
    }
    return read_range(*file, 0, file->size);
}

/** Reads a texture from a mod that has it, and else from the front end pack. Nothing without the
 *  pack. */
std::optional<df::level::TextureReader> front_end_textures() {
    const auto pack = find(df::level::kFrontEndPack);
    if (!pack) {
        return std::nullopt;
    }
    return
        [packed = df::level::pack_textures(
             [file = *pack](size_t offset, size_t size) { return read_range(file, offset, size); },
             pack->size)](std::string_view name) {
            auto own = loose_file(std::string(name));
            return own ? std::move(*own) : packed(name);
        };
}

/** The pictures of a cursor style: the cursor, and the cursor over something to press. */
constexpr std::array<std::pair<const char *, const char *>, 2> kCursors = {
    {{"cursor1.png", "cursor1_hover.png"}, {"cursor2.png", "cursor2_hover.png"}}};

/** A picture from a mod that has it, and else the one inside the program. */
std::optional<std::vector<uint8_t>> picture(const char *name) {
    if (auto own = loose_file(std::string("textures/ui/") + name)) {
        return own;
    }
    const auto built_in = std::ranges::find(kMenuPictures, std::string_view(name), &Picture::name);
    if (built_in == std::end(kMenuPictures)) {
        return std::nullopt;
    }
    return std::vector<uint8_t>(built_in->bytes.begin(), built_in->bytes.end());
}

/** The sheet of a cursor style, or nothing when a picture of it is missing. */
std::optional<dfs::sys::MenuImage> cursor(int style) {
    const auto &[plain, over] = kCursors.at(static_cast<size_t>(style));
    const auto normal = picture(plain), hover = picture(over);
    if (!normal || !hover) {
        return std::nullopt;
    }
    return df::level::cursor_sheet(*normal, *hover);
}
} // namespace

const dfs::sys::CloudPair *game_menu_clouds() {
    // Kept once found, since the renderer holds on to the pointer.
    static std::optional<dfs::sys::CloudPair> layers;
    if (!layers) {
        if (const auto textures = front_end_textures()) {
            layers = df::level::read_clouds(*textures);
        }
    }
    return layers ? &*layers : nullptr;
}

void game_use_menu_art(const df::level::LetterTables &tables) {
    dfs::sys::use_menu_art({[tables] {
                                const auto textures = front_end_textures();
                                if (!textures) {
                                    throw std::runtime_error(kNoDisc);
                                }
                                return df::level::read_menu_art(*textures, tables);
                            },
                            cursor});
}
