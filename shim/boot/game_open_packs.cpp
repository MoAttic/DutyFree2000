// SPDX-License-Identifier: GPL-3.0-or-later
#include "boot/game_open_packs.h"
#include "level/music_ogg.h"
#include "level/open_pack.h"
#include "level/pack_file.h"
#include "qcommon/com_pack.h"
#include "sys/sys_public.h"
#include <algorithm>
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

/** The sectors of one disc: where each pack starts, in the order of kOpenPacks, where the last of
 *  them ends and how many there are. */
struct DiscLayout {
    std::string_view edition;
    std::array<uint32_t, df::level::kOpenPacks.size()> starts;
    uint32_t end, sectors;
};

/** The three discs, from versions/<edition>/disc.tsv of the decompilation. The guest keeps the
 *  sectors of the packs, so a state that was saved with a disc stays good. */
constexpr std::array<DiscLayout, 3> kLayouts = {
    {{"us-2.0", {235673, 248040, 238994, 270074, 260011, 282307}, 291137, 305911},
     {"us-1.1", {235640, 248007, 238961, 270041, 259978, 281967}, 290797, 305571},
     {"eu", {235726, 260326, 251280, 239047, 272297, 282360}, 291190, 305964}}};

/** The places of the packs of a disc. They lie side by side, so each ends where the next starts. */
CdVolume volume_of(const DiscLayout &layout) {
    CdVolume volume{layout.sectors, {}};
    for (size_t i = 0; i < layout.starts.size(); ++i) {
        const uint32_t start = layout.starts[i];
        uint32_t end = layout.end;
        for (const uint32_t other : layout.starts) {
            end = other > start ? std::min(end, other) : end;
        }
        volume.places.emplace(std::string(kPackFolder) + std::string(df::level::kOpenPacks[i].name),
                              CdPlace{start, end - start});
    }
    return volume;
}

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

/** A file from the mods, or nothing. */
std::optional<std::vector<uint8_t>> mod_file(const ModSet &mods, const std::string &path) {
    try {
        const sys::Asset own = lookup_mods(mods, path);
        return own ? std::optional(asset_bytes(own.get())) : std::nullopt;
    } catch (const std::runtime_error &e) {
        // The disc server takes a system error for a file that is not there.
        throw std::runtime_error(path + " of the mod: " + e.what());
    }
}

/** A file from the mods, and else from the pack. */
std::vector<uint8_t> open_file(const PackLayers &pack, const ModSet &mods,
                               const std::string &path) {
    if (auto own = mod_file(mods, path)) {
        return std::move(*own);
    }
    const std::string text = layer_file(pack, path);
    return {text.begin(), text.end()};
}

/** The Ogg file of a music track from the mods, and else from the pack. */
sys::Asset open_song(const PackLayers &pack, const ModSet &mods, const std::string &song) {
    if (sys::Asset own = lookup_mods(mods, song)) {
        return own;
    }
    const auto found = pack.resolve(song);
    sys::Asset file(nullptr, std::fclose);
    if (found) {
        file = sys::open_asset(found->parent_path(), found->filename().string());
    }
    return file;
}
} // namespace

std::optional<std::vector<uint8_t>> layered_file(const std::optional<PackLayers> &pack,
                                                 const ModSet &mods, const std::string &path) {
    if (auto own = mod_file(mods, path)) {
        return own;
    }
    if (!pack || !pack->resolve(path)) {
        return std::nullopt;
    }
    const std::string text = layer_file(*pack, path);
    return std::vector<uint8_t>{text.begin(), text.end()};
}

std::optional<CdVolume> edition_volume(const std::filesystem::path &folder) {
    const auto manifest = read_pack_manifest(folder);
    if (!manifest) {
        return std::nullopt;
    }
    const auto layout = std::ranges::find(kLayouts, manifest->edition, &DiscLayout::edition);
    if (layout == kLayouts.end()) {
        throw std::runtime_error("pack.json names the unknown edition " + manifest->edition);
    }
    return volume_of(*layout);
}

CdBuild open_pack_build(const std::filesystem::path &folder, ModSet mods) {
    if (!read_pack_manifest(folder)) {
        return {};
    }
    return [pack = PackLayers(folder),
            mods = std::move(mods)](std::string_view path) -> std::optional<std::vector<uint8_t>> {
        const bool packed = path.starts_with(kPackFolder);
        const std::string_view name = packed ? path.substr(kPackFolder.size()) : std::string_view();
        if (!df::level::is_open_pack(name)) {
            return std::nullopt;
        }
        return df::level::build_open_pack(
            layer_file(pack, df::level::kDiscListFile), name,
            [&](const std::string &file) { return open_file(pack, mods, file); });
    };
}

CdLookup host_file_lookup(const std::filesystem::path &folder, ModSet mods) {
    std::optional<PackLayers> pack;
    if (read_pack_manifest(folder)) {
        pack.emplace(folder);
    } else if (mods.empty()) {
        return {};
    }
    return [pack = std::move(pack), mods = std::move(mods)](std::string_view path) {
        sys::Asset file = lookup_mods(mods, path);
        const std::string name = df::level::lower(std::string(path));
        if (file || !pack || !name.starts_with(kMusicFolder)) {
            return file;
        }
        if (const auto song = df::level::music_path(name.substr(kMusicFolder.size()))) {
            file = open_song(*pack, mods, *song);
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
