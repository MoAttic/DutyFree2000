// SPDX-License-Identifier: GPL-3.0-or-later
// Mod packs: manifest checking, discovery and loose file lookup over the MoTech pack rules.
#include "com_mod.h"
#include "com_fs.h"
#include "sys/sys_report.h"
#include <algorithm>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <system_error>

namespace dfs {
namespace fs = std::filesystem;

namespace {
constexpr size_t kManifestMaxBytes = 4096;
constexpr const char *kManifestName = "mod.json";

/** True when the manifest is a flat object whose only key is name and it equals the pack name. */
bool manifest_names(const std::string &text, const std::string &name) {
    using json = nlohmann::json;
    int keys = 0;
    auto count = [&keys](int depth, json::parse_event_t event, json &) {
        if (depth > 1) {
            throw std::invalid_argument("Nested mod manifest");
        }
        if (event == json::parse_event_t::key) {
            ++keys;
        }
        return true;
    };
    try {
        auto value = json::parse(text.begin(), text.end(), count, false);
        return keys == 1 && value.contains("name") && value["name"] == name;
    } catch (const std::invalid_argument &) {
        return false;
    }
}

/** Throws and names the first file whose path no lookup could ever ask for. */
void require_pack_paths(const Vfs &files, const std::string &name) {
    for (const auto &path : files.list()) {
        if (!motech_pack_path_valid(path.c_str())) {
            throw std::invalid_argument("Mod file " + name + "/" + path +
                                        " is not a lowercase pack path. Rename it.");
        }
    }
}

/** Turns a disc path into the lowercase form that packs use. */
std::string pack_path(std::string_view path) {
    std::string out(path);
    std::transform(out.begin(), out.end(), out.begin(), [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    });
    return out;
}
} // namespace

bool valid_mod_name(std::string_view name) {
    return name.find('\0') == name.npos && motech_pack_name_valid(std::string(name).c_str());
}

bool mod_loads(const fs::path &root, const std::string &name) {
    try {
        return ModPack::load(root, name).has_value();
    } catch (const std::exception &) {
        return false;
    }
}

std::optional<ModPack> ModPack::load(const fs::path &root, std::string_view name) {
    if (!valid_mod_name(name)) {
        return {};
    }
    std::string title(name);
    const auto dir = root / title;
    auto files = std::make_shared<Vfs>();
    if (!files->add(title, dir)) {
        return {};
    }
    const auto text = files->read_json(dir / kManifestName, kManifestMaxBytes);
    if (!text || !manifest_names(*text, title)) {
        return {};
    }
    require_pack_paths(*files, title);
    return ModPack(dir, std::move(title), std::move(files));
}

ModSet load_mods(const fs::path &root, const std::string &selected) {
    ModSet mods;
    if (!selected.empty()) {
        auto mod = ModPack::load(root, selected);
        if (!mod) {
            throw std::invalid_argument("Invalid mod pack " + selected + " in " + root.string() +
                                        ". Check the directory and mod.json name.");
        }
        mods.push_back(std::move(*mod));
        return mods;
    }
    for (const auto &name : Vfs().mod_folders(root)) {
        std::string why = "Check the directory and mod.json name.";
        try {
            if (auto mod = ModPack::load(root, name)) {
                mods.push_back(std::move(*mod));
                continue;
            }
        } catch (const std::exception &error) {
            why = error.what();
        }
        dfs_write_text(stderr, "boot: mod %s is not used: %s\n", name.c_str(), why.c_str());
    }
    return mods;
}

sys::Asset lookup_mods(const ModSet &mods, std::string_view path) {
    for (auto mod = mods.rbegin(); mod != mods.rend(); ++mod) {
        if (sys::Asset file = mod->lookup(path)) {
            return file;
        }
    }
    return {nullptr, std::fclose};
}

std::vector<std::string> ModPack::discover(const fs::path &root) {
    auto names = Vfs().mod_folders(root);
    std::erase_if(names, [&](const std::string &name) { return !mod_loads(root, name); });
    return names;
}

std::vector<std::string> ModPack::files() const {
    return files_->list();
}

sys::Asset ModPack::lookup(std::string_view path) const {
    if (!sys::valid_asset_path(path)) {
        throw std::invalid_argument("Invalid mod asset path");
    }
    const auto wanted = pack_path(path);
    if (wanted == kManifestName) {
        return {nullptr, std::fclose};
    }
    if (files_->resolve(wanted)) {
        return sys::open_asset(root_, wanted);
    }
    // A link never counts as absent, or the disc file under it would show through.
    if (!files_->contained(root_, wanted)) {
        throw std::system_error(std::make_error_code(std::errc::too_many_symbolic_link_levels),
                                "Mod file is a link");
    }
    return {nullptr, std::fclose};
}
} // namespace dfs
