// SPDX-License-Identifier: GPL-3.0-or-later
// Stands in for sys_disk.cpp. The test executable defines every symbol of that object, so the
// linker never pulls the real one from the library. An open file is a stream over the bytes in
// memory, and it fills the buffer of a reader the way the system does: a write into a protected
// block fails instead of faulting.
#include "fake_disk.h"
#include "sys/sys_asset.h"
#include "sys/sys_disk.h"
#include "sys/sys_public.h"
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <list>
#include <stdexcept>
#include <sys/types.h>
#include <sys/uio.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace dfs::test {
namespace fs = std::filesystem;

namespace {
/** The name a path has in the maps: no dot, no doubled and no closing slash. */
std::string key(const fs::path &path) {
    std::string name = path.lexically_normal().generic_string();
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

/** An open file: its own copy of the bytes and the place of the next read. */
struct Stream {
    std::string bytes;
    size_t at = 0;
};

ssize_t read_stream(void *cookie, char *into, size_t size) {
    auto &stream = *static_cast<Stream *>(cookie);
    const size_t count =
        std::min(size, stream.bytes.size() - std::min(stream.at, stream.bytes.size()));
    if (count == 0) {
        return 0;
    }
    iovec to{into, count};
    iovec from{stream.bytes.data() + stream.at, count};
    const ssize_t moved = process_vm_readv(getpid(), &to, 1, &from, 1, 0);
    if (moved > 0) {
        stream.at += static_cast<size_t>(moved);
    }
    return moved;
}

int seek_stream(void *cookie, off64_t *offset, int whence) {
    auto &stream = *static_cast<Stream *>(cookie);
    const off64_t base = whence == SEEK_SET   ? 0
                         : whence == SEEK_CUR ? static_cast<off64_t>(stream.at)
                                              : static_cast<off64_t>(stream.bytes.size());
    if (base + *offset < 0) {
        return -1;
    }
    stream.at = static_cast<size_t>(base + *offset);
    *offset = base + *offset;
    return 0;
}

/** The open files. The disk owns them, since the product keeps a disc open until the end and the
 *  leak check of the address sanitizer does not look behind the cookie of a stream. The list is
 *  never destroyed, since a static stream of the product closes after it would be gone. */
std::list<Stream> &open_streams() {
    static std::list<Stream> *const streams = new std::list<Stream>;
    return *streams;
}

int close_stream(void *cookie) {
    open_streams().remove_if([cookie](const Stream &stream) { return &stream == cookie; });
    return 0;
}

/** Opens a file of the fake disk for reading, or null when there is none. */
sys::Asset open_bytes(const std::string &name) {
    const auto found = fake_disk().files.find(name);
    if (found == fake_disk().files.end()) {
        return {nullptr, std::fclose};
    }
    Stream &stream = open_streams().emplace_back(Stream{found->second});
    FILE *file = fopencookie(&stream, "rb", {read_stream, nullptr, seek_stream, close_stream});
    if (file == nullptr) {
        close_stream(&stream);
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

bool remove_tree(const fs::path &path) {
    const std::string root = dfs::test::key(path);
    dfs::test::erase_tree(fake_disk().files, root);
    dfs::test::erase_tree(fake_disk().folders, root);
    dfs::test::erase_tree(fake_disk().links, root);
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
    fake_disk().links.erase(dfs::test::key(path));
    fake_disk().put(path, bytes);
    return true;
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
