// SPDX-License-Identifier: GPL-3.0-or-later
#include "game_menu_art.h"
#include "iop/cd.h"
#include "level/cloud_textures.h"
#include "level/cursor_models.h"
#include "qcommon/com_pack.h"
#include "renderer/r_cursor.h"
#include "sys/sys_disk.h"
#include "sys/sys_report.h"
#include <algorithm>
#include <array>
#include <optional>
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

/** One cursor style: the pictures a mod replaces it with, at rest and over something to press, the
 *  open files of the pack that hold its model, and what paints the model. */
struct CursorStyle {
    const char *plain, *over;
    const df::level::CursorFiles &files;
    dfs::renderer::CursorPainting (*paint)(const df::level::CursorModel &model);
};
constexpr std::array<CursorStyle, 2> kCursors = {
    {{"textures/ui/cursor1.png", "textures/ui/cursor1_hover.png", df::level::kCrystalFiles,
      dfs::renderer::paint_crystal},
     {"textures/ui/cursor2.png", "textures/ui/cursor2_hover.png", df::level::kBrickFiles,
      dfs::renderer::paint_brick}}};

/** Reads an open file from the mod in use, and else from the layers of the pack. */
std::vector<uint8_t> open_file(const dfs::PackLayers &pack, std::string_view name) {
    if (auto own = loose_file(std::string(name))) {
        return std::move(*own);
    }
    const auto path = pack.resolve(name);
    std::string bytes;
    if (!path || dfs::sys::read_file(*path, bytes) != dfs::sys::Read::ok) {
        throw std::runtime_error("The game files have no " + std::string(name) +
                                 ". Supply your disc again to restore it.");
    }
    return {bytes.begin(), bytes.end()};
}

/** The sheet of a cursor style: from the mod that has both of its pictures, and else drawn on the
 *  GPU from the open files of the pack. Nothing for a program that runs without a pack. */
std::optional<dfs::sys::MenuImage> cursor(const std::filesystem::path &folder, int style) {
    const CursorStyle &chosen = kCursors.at(static_cast<size_t>(style));
    const auto normal = loose_file(chosen.plain), hover = loose_file(chosen.over);
    if (normal && hover) {
        return df::level::cursor_sheet(*normal, *hover);
    }
    if (!dfs::read_pack_manifest(folder)) {
        return std::nullopt;
    }
    const dfs::PackLayers pack(folder);
    const auto read = [&pack](std::string_view name) { return open_file(pack, name); };
    return dfs::renderer::render_cursor(chosen.paint(df::level::load_cursor(read, chosen.files)));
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

void game_make_menu_art() {
    if (game_menu_clouds() == nullptr) {
        return;
    }
    (void)dfs::sys::menu_art();
    for (size_t style = 0; style < kCursors.size(); ++style) {
        if (dfs::sys::menu_cursor(static_cast<int>(style)) == nullptr) {
            dfs_write_text(stderr, "This program has no pack with %s, so the system cursor shows\n",
                           kCursors[style].files.model);
        }
    }
}

void game_use_menu_art(const df::level::LetterTables &tables, const std::filesystem::path &folder) {
    dfs::sys::use_menu_art({[tables] {
                                const auto textures = front_end_textures();
                                if (!textures) {
                                    throw std::runtime_error(kNoDisc);
                                }
                                return df::level::read_menu_art(*textures, tables);
                            },
                            [folder](int style) { return cursor(folder, style); }});
}
