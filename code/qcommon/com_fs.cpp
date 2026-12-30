// SPDX-License-Identifier: GPL-3.0-or-later
// The layered file view of packs and mods over MoTechVfs.
#include "com_fs.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <stdexcept>

namespace dfs {
namespace fs = std::filesystem;

namespace {
/** Bytes of the longest file path MoTech writes. */
constexpr size_t kPathBytes = 4096;

/** Collects a folder entry. */
int collect_name(void *user, const char *name) {
    static_cast<std::vector<std::string> *>(user)->emplace_back(name);
    return MOTECH_OK;
}

/** Collects a file of the merged view. */
void collect_path(void *user, const char *path, size_t) {
    static_cast<std::vector<std::string> *>(user)->emplace_back(path);
}
} // namespace

Vfs::Vfs() : vfs_(motech_vfs_create(), motech_vfs_destroy) {
    if (!vfs_) {
        throw std::runtime_error("Cannot create the pack view");
    }
    motech_vfs_set_fs(vfs_.get(), files_.table());
}

bool Vfs::add(const std::string &name, const fs::path &dir) {
    return motech_vfs_add_layer(vfs_.get(), name.c_str(), sys::portable_path(dir).c_str()) ==
           MOTECH_OK;
}

std::vector<std::string> Vfs::layers() const {
    std::vector<std::string> names;
    for (size_t i = 0; i < motech_vfs_layer_count(vfs_.get()); ++i) {
        names.emplace_back(motech_vfs_layer_name(vfs_.get(), i));
    }
    return names;
}

std::optional<Resolved> Vfs::resolve(std::string_view path) const {
    std::array<char, kPathBytes> file{};
    size_t layer = 0;
    if (path.find('\0') != path.npos ||
        motech_vfs_resolve(vfs_.get(), std::string(path).c_str(), file.data(), file.size(),
                           &layer) != MOTECH_OK) {
        return {};
    }
    const std::string text(file.data());
    return Resolved{fs::path(std::u8string(text.begin(), text.end())), layer};
}

std::vector<std::string> Vfs::list() const {
    std::vector<std::string> paths;
    if (motech_vfs_list(vfs_.get(), "", collect_path, &paths) != MOTECH_OK) {
        throw std::runtime_error("Cannot list a pack folder");
    }
    return paths;
}

std::vector<std::string> Vfs::mod_folders(const fs::path &parent) const {
    const MoTechFs &table = *files_.table();
    std::vector<std::string> names;
    const std::string folder = sys::portable_path(parent);
    const int status = table.list(table.self, folder.c_str(), collect_name, &names);
    if (status == MOTECH_ERR_NOT_FOUND) {
        return {};
    }
    if (status != MOTECH_OK) {
        throw std::runtime_error("Cannot list the folder " + folder);
    }
    std::erase_if(names, [&](const std::string &name) {
        return !motech_pack_name_valid(name.c_str()) ||
               table.kind(table.self, sys::portable_path(parent / name).c_str()) != MOTECH_FS_DIR;
    });
    std::sort(names.begin(), names.end());
    return names;
}

std::optional<std::string> Vfs::read_json(const fs::path &file, size_t max) const {
    const MoTechFs &table = *files_.table();
    void *data = nullptr;
    size_t size = 0;
    if (table.read(table.self, sys::portable_path(file).c_str(), max, &data, &size) != MOTECH_OK) {
        return {};
    }
    const std::unique_ptr<void, decltype(&std::free)> owned(data, std::free);
    if (motech_pack_validate_data(MOTECH_ASSET_DATA, data, size) != MOTECH_OK) {
        return {};
    }
    return std::string(static_cast<const char *>(data), size);
}

bool Vfs::contained(const fs::path &dir, std::string_view path) const {
    return motech_fs_contained(files_.table(), sys::portable_path(dir).c_str(),
                               std::string(path).c_str());
}
} // namespace dfs
