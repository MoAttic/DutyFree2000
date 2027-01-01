// SPDX-License-Identifier: GPL-3.0-or-later
// The editable pack: manifest, health check and the layered file lookup over MoTechVfs.
#include "com_pack.h"
#include "com_fs.h"
#include "sys/sys_asset.h"
#include "sys/sys_disk.h"
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <utility>

namespace dfs {
namespace fs = std::filesystem;

namespace {
/** Puts every mod folder under a parent on top of the layers, sorted by name. */
void add_layers(Vfs &files, const fs::path &parent) {
    for (const auto &name : files.mod_folders(parent)) {
        if (!files.add(name, parent / name)) {
            throw std::runtime_error("Cannot open the pack layer " + name);
        }
    }
}
} // namespace

std::optional<PackManifest> read_pack_manifest(const fs::path &root) {
    const auto text =
        Vfs().read_json(root / pack_manifest_name, motech_pack_max_bytes(MOTECH_ASSET_DATA));
    if (!text) {
        return {};
    }
    const auto value = nlohmann::json::parse(*text, nullptr, false);
    if (!value.is_object()) {
        return {};
    }
    PackManifest manifest;
    for (const auto &[key, target] :
         {std::pair{"game", &manifest.game}, std::pair{"edition", &manifest.edition},
          std::pair{"sha256", &manifest.sha256}}) {
        const auto it = value.find(key);
        if (it == value.end() || !it->is_string()) {
            return {};
        }
        *target = it->get<std::string>();
    }
    if (manifest.game != pack_game || manifest.edition.empty()) {
        return {};
    }
    return manifest;
}

PackLayers::PackLayers(const fs::path &root, const fs::path &user_root) {
    // The player may reach the pack through a link. Below it, MoTech follows none.
    const auto base = sys::real_path(root);
    auto files = std::make_shared<Vfs>();
    if (!files->add(MOTECH_PACK_BASE_DIR, base)) {
        throw std::runtime_error("Cannot open the pack folder");
    }
    add_layers(*files, base / "expansions");
    if (!user_root.empty()) {
        add_layers(*files, user_root / MOTECH_PACK_MODS_DIR);
    }
    files_ = std::move(files);
}

std::vector<std::string> PackLayers::layers() const {
    return files_->layers();
}

std::optional<fs::path> PackLayers::resolve(std::string_view path) const {
    auto found = files_->resolve(path);
    return found ? std::optional(std::move(found->file)) : std::nullopt;
}
} // namespace dfs
