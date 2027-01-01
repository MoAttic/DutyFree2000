// SPDX-License-Identifier: GPL-3.0-or-later
#include "boot/game_open_packs.h"
#include "level/open_pack.h"
#include "qcommon/com_pack.h"
#include "sys/sys_public.h"
#include <array>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <utility>

namespace dfs {
namespace {
/** The folder of the packs on the disc. */
constexpr std::string_view kPackFolder = "PAK/";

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

} // namespace dfs
