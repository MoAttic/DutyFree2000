// SPDX-License-Identifier: GPL-3.0-or-later
// Every read and write of the host disk that dfs::sys makes. A unit test links a disk in memory in
// its place, so keep each function here thin and put the rules that need a test in its caller.
#include "sys_disk.h"
#include "sys_asset.h"
#include "sys_public.h"
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#ifdef _WIN32
#include <io.h>
#include <windows.h>
#endif

namespace dfs::sys {
namespace fs = std::filesystem;

namespace {
#ifdef _WIN32
/** Writes the bytes to a temp file next to path and moves it over path in one step. */
bool replace_file(const std::filesystem::path &path, std::string_view bytes) {
    wchar_t temp[MAX_PATH];
    auto parent = path.has_parent_path() ? path.parent_path() : std::filesystem::path(L".");
    if (!GetTempFileNameW(parent.c_str(), L"dfs", 0, temp))
        return false;
    std::ofstream file(std::filesystem::path(temp), std::ios::binary);
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    file.close();
    if (file && MoveFileExW(temp, path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(temp);
    return false;
}
#else
/** Writes every byte to a file descriptor, retrying on interrupts, and false on the first failure.
 */
bool write_all(int fd, std::string_view bytes) {
    while (!bytes.empty()) {
        const auto n = write(fd, bytes.data(), bytes.size());
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return false;
        }
        bytes.remove_prefix(static_cast<size_t>(n));
    }
    return true;
}

/** Writes the bytes to a temp file next to path, flushes it and renames it over path. */
bool replace_file(const std::filesystem::path &path, std::string_view bytes) {
    auto temp = path.string() + ".XXXXXX";
    const int fd = mkstemp(temp.data());
    if (fd < 0) {
        return false;
    }
    bool ok = write_all(fd, bytes);
    if (ok) {
        ok = fsync(fd) == 0;
    }
    if (close(fd) == 0 && ok && std::rename(temp.c_str(), path.c_str()) == 0) {
        return true;
    }
    if (std::remove(temp.c_str()) != 0) {
        std::perror("cannot remove the temporary file");
    }
    return false;
}
#endif

#ifdef _WIN32
/** Refuses a link in any component of the path. Returns false when a component is missing. */
bool check_components(std::filesystem::path &file, std::string_view path) {
    for (const auto &part : std::filesystem::path(path)) {
        file /= part;
        const auto attributes = GetFileAttributesW(file.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            const auto code = GetLastError();
            if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND) {
                return false;
            }
            throw std::system_error(static_cast<int>(code), std::system_category(),
                                    "Cannot inspect asset");
        }
        if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            throw std::invalid_argument("Invalid asset link");
        }
    }
    return true;
}

/** Opens the asset for reading without following a link. Sets errno to ENOENT when it is absent. */
int open_asset_fd(const std::filesystem::path &root, std::string_view path) {
    auto file = root;
    if (!check_components(file, path)) {
        errno = ENOENT;
        return -1;
    }
    auto handle = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(),
                                "Cannot open asset");
    }
    const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_RDONLY | _O_BINARY);
    if (fd < 0) {
        CloseHandle(handle);
    }
    return fd;
}
#else
/**
 * Opens the asset for reading. Each component opens relative to its parent so a link swap cannot
 * escape the root.
 */
int open_asset_fd(const std::filesystem::path &root, std::string_view path) {
    constexpr int flags = O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK;
    int fd = open(root.c_str(), flags | O_DIRECTORY);
    while (fd >= 0) {
        const auto slash = path.find('/');
        const auto part = std::string(path.substr(0, slash));
        const int next = openat(fd, part.c_str(), flags | (slash == path.npos ? 0 : O_DIRECTORY));
        const int error = errno;
        close(fd);
        fd = next;
        if (fd < 0) {
            errno = error;
            break;
        }
        if (slash == path.npos) {
            break;
        }
        path.remove_prefix(slash + 1);
    }
    return fd;
}
#endif
} // namespace

/** Loads a whole regular file and tells a missing file from a failed read. */
Read read_file(const std::filesystem::path &path, std::string &out) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        return ec == std::errc::no_such_file_or_directory ? Read::missing : Read::error;
    }
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    auto size = input.tellg();
    if (size < 0 || !input.seekg(0)) {
        return Read::error;
    }
    const auto length = static_cast<std::streamoff>(size);
    if (length > std::numeric_limits<std::streamsize>::max()) {
        return Read::error;
    }
    const auto count = static_cast<std::streamsize>(length);
    std::string data(static_cast<size_t>(count), '\0');
    if (!input.read(data.data(), count)) {
        return Read::error;
    }
    out.swap(data);
    return Read::ok;
}

/** Creates the parent folder and replaces the file through a temp file. */
bool write_atomic(const std::filesystem::path &path, std::string_view bytes) {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    if (ec) {
        return false;
    }
    return replace_file(path, bytes);
}

/** Creates the parent folder and hands the write to MoTech, which owns the access rules. */
int write_private(const fs::path &path, std::string_view bytes) {
    std::error_code ec;
    if (path.has_parent_path()) {
        fs::create_directories(path.parent_path(), ec);
    }
    if (ec) {
        return MOTECH_ERR_IO;
    }
    const MoTechFs *host = motech_fs_host();
    return host->write_private(host->self, portable_path(path).c_str(), bytes.data(), bytes.size());
}

bool write_file(const fs::path &path, std::string_view bytes) {
    FILE *file = std::fopen(path.string().c_str(), "wb");
    if (!file) {
        return false;
    }
    const bool written = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    return std::fclose(file) == 0 && written;
}

bool make_folders(const fs::path &path) {
    std::error_code error;
    fs::create_directories(path, error);
    return !error;
}

fs::path executable_path() {
    std::error_code error;
    auto program = fs::canonical("/proc/self/exe", error);
    return error ? fs::path{} : program;
}

Asset open_asset(const std::filesystem::path &root, std::string_view path) {
    if (!valid_asset_path(path)) {
        throw std::invalid_argument("Invalid asset path");
    }
    const int fd = open_asset_fd(root, path);
    if (fd < 0) {
        if (errno == ENOENT) {
            return {nullptr, std::fclose};
        }
        throw std::system_error(errno, std::generic_category(), "Cannot open asset");
    }
    struct stat info{};
    if (fstat(fd, &info) == 0 && S_ISREG(info.st_mode)) {
        if (auto file = fdopen(fd, "rb")) {
            return {file, std::fclose};
        }
    }
    close(fd);
    throw std::system_error(std::make_error_code(std::errc::invalid_argument),
                            "Invalid asset file");
}

Asset open_image(const fs::path &path) {
    return {std::fopen(path.string().c_str(), "rb"), std::fclose};
}

bool is_folder(const fs::path &path) {
    std::error_code error;
    return fs::is_directory(path, error);
}

fs::path real_path(const fs::path &path) {
    return fs::canonical(path);
}

MoTechFsKind path_kind(const fs::path &path) {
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

bool is_file(const fs::path &path) {
    std::error_code error;
    return fs::is_regular_file(path, error);
}

std::optional<std::uintmax_t> file_bytes(const fs::path &path) {
    std::error_code error;
    const auto bytes = fs::file_size(path, error);
    return error ? std::nullopt : std::optional(bytes);
}

void make_folder(const fs::path &path) {
    std::error_code ignored; // the caller asks for the kind of the path afterwards
    fs::create_directory(path, ignored);
}

bool list_names(const fs::path &path, std::vector<fs::path> &names) {
    std::error_code error;
    for (fs::directory_iterator it(path, error), end; !error && it != end; it.increment(error)) {
        names.push_back(it->path().filename());
    }
    return !error;
}

bool remove_tree(const fs::path &path) {
    std::error_code error;
    fs::remove_all(path, error);
    return !error;
}

bool move_file(const fs::path &from, const fs::path &to) {
    std::error_code error;
    fs::rename(from, to, error);
    return !error;
}
} // namespace dfs::sys
