// SPDX-License-Identifier: GPL-3.0-or-later
// The editable pack: manifest, health check and the layered file lookup.
#include "com_pack.h"
#include "com_mod.h"
#include <algorithm>
#include <nlohmann/json.hpp>
#include <utility>

namespace dfs {
namespace fs = std::filesystem;

namespace {
/** Appends the valid mod directories under a parent to the layers, sorted by name. */
void add_layers(std::vector<fs::path> &out, const fs::path &parent) {
    std::error_code error;
    if (!fs::is_directory(fs::symlink_status(parent, error))) {
        return;
    }
    std::vector<fs::path> found;
    for (fs::directory_iterator it(parent, error), end; !error && it != end; it.increment(error)) {
        if (fs::is_directory(it->symlink_status()) &&
            valid_mod_name(it->path().filename().string())) {
            found.push_back(it->path());
        }
    }
    std::sort(found.begin(), found.end());
    out.insert(out.end(), found.begin(), found.end());
}
} // namespace

std::optional<PackManifest> read_pack_manifest(const fs::path &root) {
    std::ifstream in(root / pack_manifest_name, std::ios::binary);
    if (!in) {
        return {};
    }
    const auto value = nlohmann::json::parse(in, nullptr, false);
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

PackCheck check_pack(const fs::path &root, const std::vector<std::string> &required) {
    PackCheck result;
    if (!read_pack_manifest(root)) {
        return result;
    }
    for (const char *dir : pack_dirs) {
        std::error_code error;
        if (!fs::is_directory(root / dir, error)) {
            result.missing.push_back(dir);
        }
    }
    const PackLayers layers(root);
    for (const auto &path : required) {
        if (!layers.resolve(path)) {
            result.missing.push_back(path);
        }
    }
    result.state = result.missing.empty() ? PackState::Ready : PackState::MissingAssets;
    return result;
}

std::string pack_prompt(PackState state) {
    switch (state) {
    case PackState::Ready:
        return {};
    case PackState::MissingAssets:
        return "Some game files are missing. Supply your disc or reinstall DutyFree2000 to restore "
               "them. Your saves and settings are kept.";
    case PackState::NeedsDisc:
        break;
    }
    return "This install is older or incomplete. Supply your disc or reinstall DutyFree2000 to "
           "rebuild it. Your saves and settings are kept.";
}

PackLayers::PackLayers(const fs::path &root, const fs::path &user_root) {
    layers_.push_back(root);
    add_layers(layers_, root / "expansions");
    if (!user_root.empty()) {
        add_layers(layers_, user_root / "mods");
    }
}

std::optional<fs::path> PackLayers::resolve(std::string_view path) const {
    if (!sys::valid_asset_path(path)) {
        return {};
    }
    for (auto layer = layers_.rbegin(); layer != layers_.rend(); ++layer) {
        const auto candidate = *layer / std::string(path);
        std::error_code error;
        if (fs::is_regular_file(fs::symlink_status(candidate, error))) {
            return candidate;
        }
    }
    return {};
}
} // namespace dfs
