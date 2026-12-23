// SPDX-License-Identifier: GPL-3.0-or-later
// Safe asset access: path checks, link refusing opens and the small settings file store.
#include "com_public.h"
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef _WIN32
#include <io.h>
#include <windows.h>
#endif

namespace dfs {
namespace {
/** True for a file name with no directory part, no dot component and no zero byte. */
bool leaf(const std::filesystem::path &name) {
    return !name.empty() && !name.has_parent_path() && name != "." && name != ".." &&
           name.native().find(std::filesystem::path::value_type{}) == std::string::npos;
}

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

bool valid_asset_path(std::string_view path) {
    if (path.find_first_of("\\:\0", 0, 3) != path.npos) {
        return false;
    }
    for (;;) {
        const auto slash = path.find('/');
        const auto part = path.substr(0, slash);
        if (part.empty() || part == "." || part == "..") {
            return false;
        }
        if (slash == path.npos) {
            return true;
        }
        path.remove_prefix(slash + 1);
    }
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

sys::Read Files::load(const std::filesystem::path &name, std::string &out) const {
    if (!leaf(name)) {
        return sys::Read::error;
    }
    return sys::read_file(root / name, out);
}

bool Files::save(const std::filesystem::path &name, std::string_view bytes) const {
    return leaf(name) && sys::write_atomic(root / name, bytes);
}
} // namespace dfs
