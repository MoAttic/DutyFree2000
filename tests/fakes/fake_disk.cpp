// SPDX-License-Identifier: GPL-3.0-or-later
// Stands in for sys_disk.cpp. The test executable defines every symbol of that object, so the
// linker never pulls the real one from the library. No call touches a disk.
#include "fake_disk.h"
#include "sys/sys_asset.h"
#include "sys/sys_disk.h"
#include "sys/sys_public.h"
#include <algorithm>
#include <cstdio>
#include <stdexcept>
#include <sys/mman.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace dfs::test {
namespace fs = std::filesystem;

namespace {
/** The name a path has in the maps: no dot, no doubled and no closing slash. */
std::string key(const fs::path &path) {
    std::string name = path.generic_string();
    // Normalising allocates once per component, which the address sanitizer makes slow, and the
    // pack lookups ask for tens of thousands of names. Only a name that could change pays for it.
    if (name.starts_with('.') || name.find("/.") != name.npos || name.find("//") != name.npos) {
        name = path.lexically_normal().generic_string();
    }
    while (name.size() > 1 && name.back() == '/') {
        name.pop_back();
    }
    return name.empty() ? "." : name;
}

/** The name of the folder that holds a name. */
std::string parent_of(const std::string &name) {
    const std::string parent = fs::path(name).parent_path().generic_string();
    return parent.empty() ? "." : parent;
}

/** Opens a file of the fake disk for reading, or null when there is none. The stream reads a memory
 *  file, so the system fills the buffer of a reader as it does from a disc. */
sys::Asset open_bytes(const std::string &name) {
    const auto found = fake_disk().files.find(name);
    if (found == fake_disk().files.end()) {
        return {nullptr, std::fclose};
    }
    const std::string &bytes = found->second;
    const int fd = memfd_create("fake-disk", MFD_CLOEXEC);
    if (fd < 0 || pwrite(fd, bytes.data(), bytes.size(), 0) != static_cast<ssize_t>(bytes.size())) {
        throw std::runtime_error("Cannot hold a fake file in memory");
    }
    FILE *file = fdopen(fd, "rb");
    if (file == nullptr) {
        close(fd);
    }
    return {file, std::fclose};
}

/** The names in a map or set that are inside a folder, at any depth. */
template <class Entries> void erase_tree(Entries &entries, const std::string &root) {
    std::erase_if(entries, [&](const auto &entry) {
        const std::string *name = nullptr;
        if constexpr (requires { entry.first; }) {
            name = &entry.first;
        } else {
            name = &entry;
        }
        return *name == root || name->starts_with(root + "/");
    });
}
} // namespace

FakeDisk &fake_disk() {
    static FakeDisk disk;
    return disk;
}

void FakeDisk::make_folders(const fs::path &path) {
    for (std::string name = key(path); folders.insert(name).second; name = parent_of(name)) {
    }
}

void FakeDisk::put(const fs::path &path, std::string_view bytes) {
    make_folders(parent_of(key(path)));
    files[key(path)] = std::string(bytes);
}

void FakeDisk::link(const fs::path &path) {
    make_folders(parent_of(key(path)));
    links.insert(key(path));
}

std::string FakeDisk::text(const fs::path &path) const {
    const auto found = files.find(key(path));
    return found == files.end() ? std::string() : found->second;
}

bool FakeDisk::has(const fs::path &path) const {
    const std::string name = key(path);
    return files.contains(name) || folders.contains(name) || links.contains(name);
}

} // namespace dfs::test

namespace dfs::sys {
namespace fs = std::filesystem;
using dfs::test::fake_disk;

MoTechFsKind path_kind(const fs::path &path) {
    const std::string name = dfs::test::key(path);
    if (fake_disk().links.contains(name)) {
        return MOTECH_FS_SYMLINK;
    }
    if (fake_disk().folders.contains(name)) {
        return MOTECH_FS_DIR;
    }
    return fake_disk().files.contains(name) ? MOTECH_FS_FILE : MOTECH_FS_MISSING;
}

bool is_file(const fs::path &path) {
    return path_kind(path) == MOTECH_FS_FILE;
}

std::optional<std::uintmax_t> file_bytes(const fs::path &path) {
    if (path_kind(path) != MOTECH_FS_FILE) {
        return std::nullopt;
    }
    return fake_disk().files.at(dfs::test::key(path)).size();
}

void make_folder(const fs::path &path) {
    const std::string name = dfs::test::key(path);
    if (path_kind(path) == MOTECH_FS_MISSING &&
        fake_disk().folders.contains(dfs::test::parent_of(name))) {
        fake_disk().folders.insert(name);
    }
}

bool list_names(const fs::path &path, std::vector<fs::path> &names) {
    const std::string folder = dfs::test::key(path);
    if (!fake_disk().folders.contains(folder)) {
        return false;
    }
    const auto add = [&](const std::string &name) {
        if (name != folder && dfs::test::parent_of(name) == folder) {
            names.push_back(fs::path(name).filename());
        }
    };
    for (const auto &[name, bytes] : fake_disk().files) {
        add(name);
    }
    for (const auto &name : fake_disk().folders) {
        add(name);
    }
    for (const auto &name : fake_disk().links) {
        add(name);
    }
    return true;
}

fs::path real_path(const fs::path &path) {
    if (path_kind(path) == MOTECH_FS_MISSING) {
        throw fs::filesystem_error("No such file", path,
                                   std::make_error_code(std::errc::no_such_file_or_directory));
    }
    return fs::path(dfs::test::key(path));
}

bool remove_tree(const fs::path &path) {
    const std::string root = dfs::test::key(path);
    dfs::test::erase_tree(fake_disk().files, root);
    dfs::test::erase_tree(fake_disk().folders, root);
    dfs::test::erase_tree(fake_disk().links, root);
    return true;
}

bool move_file(const fs::path &from, const fs::path &to) {
    const std::string source = dfs::test::key(from), target = dfs::test::key(to);
    if (path_kind(to) == MOTECH_FS_DIR ||
        !fake_disk().folders.contains(dfs::test::parent_of(target))) {
        return false;
    }
    fake_disk().files[target] = fake_disk().files.at(source);
    fake_disk().files.erase(source);
    return true;
}

Read read_file(const fs::path &path, std::string &out) {
    const auto kind = path_kind(path);
    if (kind != MOTECH_FS_FILE) {
        return kind == MOTECH_FS_MISSING ? Read::missing : Read::error;
    }
    out = fake_disk().text(path);
    return Read::ok;
}

bool write_atomic(const fs::path &path, std::string_view bytes) {
    if (path_kind(path) == MOTECH_FS_DIR) {
        return false;
    }
    for (auto folder = fs::path(dfs::test::key(path)).parent_path(); folder.has_relative_path();
         folder = folder.parent_path()) {
        if (fake_disk().files.contains(folder.generic_string())) {
            return false;
        }
    }
    fake_disk().links.erase(dfs::test::key(path));
    fake_disk().put(path, bytes);
    return true;
}

int write_private(const fs::path &path, std::string_view bytes) {
    if (!write_atomic(path, bytes)) {
        return MOTECH_ERR_IO;
    }
    fake_disk().owner_only.insert(dfs::test::key(path));
    return MOTECH_OK;
}

bool write_file(const fs::path &path, std::string_view bytes) {
    const std::string name = dfs::test::key(path);
    if (path_kind(path) == MOTECH_FS_DIR ||
        !fake_disk().folders.contains(dfs::test::parent_of(name))) {
        return false;
    }
    fake_disk().files[name] = std::string(bytes);
    return true;
}

bool make_folders(const fs::path &path) {
    for (auto folder = fs::path(dfs::test::key(path)); folder.has_relative_path();
         folder = folder.parent_path()) {
        if (fake_disk().files.contains(folder.generic_string())) {
            return false;
        }
    }
    fake_disk().make_folders(path);
    return true;
}

fs::path executable_path() {
    return fake_disk().program;
}

Asset open_asset(const fs::path &root, std::string_view path) {
    if (!valid_asset_path(path)) {
        throw std::invalid_argument("Invalid asset path");
    }
    return dfs::test::open_bytes(dfs::test::key(root / fs::path(path)));
}

Asset open_image(const fs::path &path) {
    return dfs::test::open_bytes(dfs::test::key(path));
}

bool is_folder(const fs::path &path) {
    return path_kind(path) == MOTECH_FS_DIR;
}
} // namespace dfs::sys
