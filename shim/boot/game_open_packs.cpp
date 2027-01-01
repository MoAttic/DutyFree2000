// SPDX-License-Identifier: GPL-3.0-or-later
#include "boot/game_open_packs.h"
#include "level/music_ogg.h"
#include "level/open_pack.h"
#include "level/pack_file.h"
#include "qcommon/com_pack.h"
#include "sys/sys_public.h"
#include <array>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
extern "C" {
#include "game/g_promote.h"
}

namespace dfs {
namespace {
/** The folder of the packs on the disc. */
constexpr std::string_view kPackFolder = "PAK/";
/** The folder of the music on the disc, in lower case. */
constexpr std::string_view kMusicFolder = "music/";

/** The bytes of an open asset. */
std::vector<uint8_t> asset_bytes(std::FILE *file) {
    std::vector<uint8_t> out;
    std::array<uint8_t, BUFSIZ> block{};
    for (size_t got = 0; (got = std::fread(block.data(), 1, block.size(), file)) != 0;) {
        out.insert(out.end(), block.data(), block.data() + got);
    }
    if (std::ferror(file) != 0) {
        throw std::runtime_error("the file cannot be read");
    }
    return out;
}

/** A file from the highest layer of the pack that has it. */
std::string layer_file(const PackLayers &pack, const std::string &path) {
    const auto found = pack.resolve(path);
    std::string text;
    if (!found || sys::read_file(*found, text) != sys::Read::ok) {
        throw std::runtime_error("The game files have no " + path +
                                 ". Supply your disc again to restore it.");
    }
    return text;
}

/** A file from the mod, or nothing. */
std::optional<std::vector<uint8_t>> mod_file(const std::optional<ModPack> &mod,
                                             const std::string &path) {
    if (!mod) {
        return std::nullopt;
    }
    try {
        const sys::Asset own = mod->lookup(path);
        return own ? std::optional(asset_bytes(own.get())) : std::nullopt;
    } catch (const std::runtime_error &e) {
        // The disc server takes a system error for a file that is not there.
        throw std::runtime_error(path + " of the mod: " + e.what());
    }
}

/** A file from the mod, and else from the pack. */
std::vector<uint8_t> open_file(const PackLayers &pack, const std::optional<ModPack> &mod,
                               const std::string &path) {
    if (auto own = mod_file(mod, path)) {
        return std::move(*own);
    }
    const std::string text = layer_file(pack, path);
    return {text.begin(), text.end()};
}

/** The Ogg file of a music track from the mod, and else from the pack. */
sys::Asset open_song(const PackLayers &pack, const std::optional<ModPack> &mod,
                     const std::string &song) {
    if (mod) {
        if (sys::Asset own = mod->lookup(song)) {
            return own;
        }
    }
    const auto found = pack.resolve(song);
    sys::Asset file(nullptr, std::fclose);
    if (found) {
        file = sys::open_asset(found->parent_path(), found->filename().string());
    }
    return file;
}
} // namespace

CdBuild open_pack_build(const std::filesystem::path &folder, std::optional<ModPack> mod) {
    if (!read_pack_manifest(folder)) {
        return {};
    }
    return [pack = PackLayers(folder),
            mod = std::move(mod)](std::string_view path) -> std::optional<std::vector<uint8_t>> {
        const bool packed = path.starts_with(kPackFolder);
        const std::string_view name = packed ? path.substr(kPackFolder.size()) : std::string_view();
        if (!df::level::is_open_pack(name)) {
            return std::nullopt;
        }
        return df::level::build_open_pack(
            layer_file(pack, df::level::kDiscListFile), name,
            [&](const std::string &file) { return open_file(pack, mod, file); });
    };
}

CdLookup host_file_lookup(const std::filesystem::path &folder, std::optional<ModPack> mod) {
    std::optional<PackLayers> pack;
    if (read_pack_manifest(folder)) {
        pack.emplace(folder);
    } else if (!mod) {
        return {};
    }
    return [pack = std::move(pack), mod = std::move(mod)](std::string_view path) {
        sys::Asset file = mod ? mod->lookup(path) : sys::Asset(nullptr, std::fclose);
        const std::string name = df::level::lower(std::string(path));
        if (file || !pack || !name.starts_with(kMusicFolder)) {
            return file;
        }
        if (const auto song = df::level::music_path(name.substr(kMusicFolder.size()))) {
            file = open_song(*pack, mod, *song);
        }
        if (!file) {
            throw std::system_error(std::make_error_code(std::errc::no_such_file_or_directory),
                                    std::string(path));
        }
        return file;
    };
}

std::string console_region(const std::filesystem::path &program) {
    if (const auto manifest = read_pack_manifest(program.parent_path())) {
        const std::string_view region = pack_region(manifest->edition);
        if (region.empty()) {
            throw std::runtime_error("pack.json names the unknown edition " + manifest->edition);
        }
        return std::string(region);
    }
    const bool europe = std::string_view(game_version()) == "eu" ||
                        program.filename().string().starts_with("SLES_");
    return europe ? "eu" : "us";
}

} // namespace dfs
