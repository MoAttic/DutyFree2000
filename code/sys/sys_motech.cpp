// SPDX-License-Identifier: GPL-3.0-or-later
// The MoTech file table over the host disk. MoTech calls it from C, so no exception leaves it.
#include "sys_motech.h"
#include "sys_disk.h"
#include "sys_public.h"
#include <cstdlib>
#include <cstring>
#include <exception>
#include <utility>
#include <vector>

namespace dfs::sys {
namespace fs = std::filesystem;

namespace {
/** Finds the host path of a UTF-8 name under the root the table was opened on. */
fs::path host_path(const void *self, const char *name) {
    const std::u8string text(name, name + std::strlen(name));
    return *static_cast<const fs::path *>(self) / fs::path(text);
}

/** Runs an action and turns an exception into a status, so none crosses the C caller. */
template <class Action> int guarded(Action action) {
    try {
        return action();
    } catch (const std::exception &) {
        return MOTECH_ERR_IO;
    }
}

/** Copies bytes into a heap buffer with one extra zero byte, which the C caller frees. */
int hand_over(const std::string &bytes, void **data, size_t *size) {
    auto *copy = static_cast<char *>(std::malloc(bytes.size() + 1));
    if (copy == nullptr) {
        return MOTECH_ERR_NOMEM;
    }
    std::memcpy(copy, bytes.c_str(), bytes.size() + 1);
    *data = copy;
    *size = bytes.size();
    return MOTECH_OK;
}

/** Reads a whole regular file that is no larger than max. */
int read_whole(const fs::path &path, size_t max, void **data, size_t *size) {
    const auto kind = path_kind(path);
    if (kind == MOTECH_FS_SYMLINK) {
        return MOTECH_ERR_INVALID;
    }
    if (kind != MOTECH_FS_FILE) {
        return kind == MOTECH_FS_MISSING ? MOTECH_ERR_NOT_FOUND : MOTECH_ERR_IO;
    }
    if (const auto bytes = file_bytes(path); bytes && *bytes > max) {
        return MOTECH_ERR_FORMAT;
    }
    std::string bytes;
    return read_file(path, bytes) == Read::ok ? hand_over(bytes, data, size) : MOTECH_ERR_IO;
}

/** Lists the names of a folder and hands each one to the visitor until it stops. An absent folder
 * is not found, and one that cannot be read to its end is an I/O error. */
int list_folder(const fs::path &path, MoTechFsNameFn visit, void *user) {
    const auto kind = path_kind(path);
    if (kind != MOTECH_FS_DIR) {
        return kind == MOTECH_FS_MISSING ? MOTECH_ERR_NOT_FOUND : MOTECH_ERR_IO;
    }
    std::vector<fs::path> names;
    if (!list_names(path, names)) {
        return MOTECH_ERR_IO;
    }
    for (const auto &name : names) {
        if (const int status = visit(user, portable_path(name).c_str()); status != MOTECH_OK) {
            return status;
        }
    }
    return MOTECH_OK;
}

/** The kind entry of the table. */
MoTechFsKind table_kind(void *self, const char *path) {
    auto kind = MOTECH_FS_MISSING;
    (void)guarded([&] {
        kind = path_kind(host_path(self, path));
        return MOTECH_OK;
    });
    return kind;
}

/** The read entry of the table. */
int table_read(void *self, const char *path, size_t max, void **data, size_t *size) {
    return guarded([&] { return read_whole(host_path(self, path), max, data, size); });
}

/** The write entry of the table. It replaces the file in one step. */
int table_write(void *self, const char *path, const void *data, size_t size) {
    return guarded([&]() -> int {
        const auto file = host_path(self, path);
        if (path_kind(file) == MOTECH_FS_SYMLINK) {
            return MOTECH_ERR_INVALID;
        }
        const std::string_view bytes(static_cast<const char *>(data), size);
        return write_atomic(file, bytes) ? MOTECH_OK : MOTECH_ERR_IO;
    });
}

/** The write_private entry of the table. */
int table_write_private(void *self, const char *path, const void *data, size_t size) {
    return guarded([&]() -> int {
        const auto file = host_path(self, path);
        if (path_kind(file) == MOTECH_FS_SYMLINK) {
            return MOTECH_ERR_INVALID;
        }
        return write_private(file, {static_cast<const char *>(data), size});
    });
}

/** The mkdir entry of the table. */
int table_mkdir(void *self, const char *path) {
    return guarded([&]() -> int {
        const auto folder = host_path(self, path);
        make_folder(folder);
        return path_kind(folder) == MOTECH_FS_DIR ? MOTECH_OK : MOTECH_ERR_IO;
    });
}

/** The list entry of the table. */
int table_list(void *self, const char *dir, MoTechFsNameFn visit, void *user) {
    return guarded([&] { return list_folder(host_path(self, dir), visit, user); });
}

/** The remove_all entry of the table. */
int table_remove_all(void *self, const char *path) {
    return guarded(
        [&]() -> int { return remove_tree(host_path(self, path)) ? MOTECH_OK : MOTECH_ERR_IO; });
}

/** The move entry of the table. It replaces the file at the new path in one step. */
int table_move(void *self, const char *from, const char *to) {
    return guarded([&]() -> int {
        const auto source = host_path(self, from), target = host_path(self, to);
        const auto kind = path_kind(source);
        if (kind == MOTECH_FS_SYMLINK || path_kind(target) == MOTECH_FS_SYMLINK) {
            return MOTECH_ERR_INVALID;
        }
        if (kind != MOTECH_FS_FILE) {
            return MOTECH_ERR_NOT_FOUND;
        }
        return move_file(source, target) ? MOTECH_OK : MOTECH_ERR_IO;
    });
}
} // namespace

std::string portable_path(const fs::path &path) {
    const auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}

HostFs::HostFs(fs::path root)
    : root_(std::move(root)),
      table_{&root_,     table_kind,       table_read,          table_write, table_mkdir,
             table_list, table_remove_all, table_write_private, table_move} {}
} // namespace dfs::sys
