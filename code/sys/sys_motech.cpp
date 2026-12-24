// SPDX-License-Identifier: GPL-3.0-or-later
// The MoTech file table over the host disk. MoTech calls it from C, so no exception leaves it.
#include "sys_motech.h"
#include "sys_public.h"
#include <cstdlib>
#include <cstring>
#include <exception>
#include <system_error>
#include <utility>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#endif

namespace dfs::sys {
namespace fs = std::filesystem;

namespace {
/** Finds the host path of a UTF-8 name under the root the table was opened on. */
fs::path host_path(const void *self, const char *name) {
    const std::u8string text(name, name + std::strlen(name));
    return *static_cast<const fs::path *>(self) / fs::path(text);
}

/** Tells what lives at a host path without following a link. */
MoTechFsKind kind_of(const fs::path &path) {
#ifdef _WIN32
    const auto attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        return MOTECH_FS_MISSING;
    }
    if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        return MOTECH_FS_SYMLINK;
    }
    return (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ? MOTECH_FS_DIR : MOTECH_FS_FILE;
#else
    std::error_code error;
    const auto status = fs::symlink_status(path, error);
    if (fs::is_symlink(status)) {
        return MOTECH_FS_SYMLINK;
    }
    if (fs::is_directory(status)) {
        return MOTECH_FS_DIR;
    }
    return fs::is_regular_file(status) ? MOTECH_FS_FILE : MOTECH_FS_MISSING;
#endif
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
    const auto kind = kind_of(path);
    if (kind == MOTECH_FS_SYMLINK) {
        return MOTECH_ERR_INVALID;
    }
    if (kind != MOTECH_FS_FILE) {
        return kind == MOTECH_FS_MISSING ? MOTECH_ERR_NOT_FOUND : MOTECH_ERR_IO;
    }
    std::error_code error;
    if (fs::file_size(path, error) > max && !error) {
        return MOTECH_ERR_FORMAT;
    }
    std::string bytes;
    return read_file(path, bytes) == Read::ok ? hand_over(bytes, data, size) : MOTECH_ERR_IO;
}

/** Lists the names of a folder and hands each one to the visitor until it stops. An absent folder
 * is not found, and one that cannot be read to its end is an I/O error. */
int list_folder(const fs::path &path, MoTechFsNameFn visit, void *user) {
    const auto kind = kind_of(path);
    if (kind != MOTECH_FS_DIR) {
        return kind == MOTECH_FS_MISSING ? MOTECH_ERR_NOT_FOUND : MOTECH_ERR_IO;
    }
    std::error_code error;
    std::vector<fs::path> names;
    for (fs::directory_iterator it(path, error), end; !error && it != end; it.increment(error)) {
        names.push_back(it->path().filename());
    }
    if (error) {
        return MOTECH_ERR_IO;
    }
    for (const auto &name : names) {
        if (const int status = visit(user, motech_path(name).c_str()); status != MOTECH_OK) {
            return status;
        }
    }
    return MOTECH_OK;
}

/** The kind entry of the table. */
MoTechFsKind table_kind(void *self, const char *path) {
    auto kind = MOTECH_FS_MISSING;
    (void)guarded([&] {
        kind = kind_of(host_path(self, path));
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
        if (kind_of(file) == MOTECH_FS_SYMLINK) {
            return MOTECH_ERR_INVALID;
        }
        const std::string_view bytes(static_cast<const char *>(data), size);
        return write_atomic(file, bytes) ? MOTECH_OK : MOTECH_ERR_IO;
    });
}

/** The mkdir entry of the table. */
int table_mkdir(void *self, const char *path) {
    return guarded([&]() -> int {
        const auto folder = host_path(self, path);
        std::error_code error;
        fs::create_directory(folder, error);
        return kind_of(folder) == MOTECH_FS_DIR ? MOTECH_OK : MOTECH_ERR_IO;
    });
}

/** The list entry of the table. */
int table_list(void *self, const char *dir, MoTechFsNameFn visit, void *user) {
    return guarded([&] { return list_folder(host_path(self, dir), visit, user); });
}

/** The remove_all entry of the table. */
int table_remove_all(void *self, const char *path) {
    return guarded([&]() -> int {
        std::error_code error;
        fs::remove_all(host_path(self, path), error);
        return error ? MOTECH_ERR_IO : MOTECH_OK;
    });
}
} // namespace

std::string motech_path(const fs::path &path) {
    const auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}

HostFs::HostFs(fs::path root)
    : root_(std::move(root)), table_{&root_,      table_kind, table_read,      table_write,
                                     table_mkdir, table_list, table_remove_all} {}
} // namespace dfs::sys
