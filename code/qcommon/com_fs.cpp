// SPDX-License-Identifier: GPL-3.0-or-later
#include "com_public.h"
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef _WIN32
#include <io.h>
#include <windows.h>
#endif

namespace dfs {
bool valid_asset_path(std::string_view path) {
    if (path.find_first_of("\\:\0", 0, 3) != path.npos)
        return false;
    for (;;) {
        auto slash = path.find('/');
        auto part = path.substr(0, slash);
        if (part.empty() || part == "." || part == "..")
            return false;
        if (slash == path.npos)
            return true;
        path.remove_prefix(slash + 1);
    }
}

// Open each component relative to its parent so a link swap cannot escape the root.
Asset open_asset(const std::filesystem::path &root, std::string_view path) {
    if (!valid_asset_path(path))
        throw std::invalid_argument("Invalid asset path");
#ifdef _WIN32
    auto file = root;
    for (const auto &part : std::filesystem::path(path)) {
        file /= part;
        auto attributes = GetFileAttributesW(file.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            auto code = GetLastError();
            if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND)
                return {nullptr, std::fclose};
            throw std::system_error(code, std::system_category(), "Cannot inspect asset");
        }
        if (attributes & FILE_ATTRIBUTE_REPARSE_POINT)
            throw std::invalid_argument("Invalid asset link");
    }
    auto handle = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        throw std::system_error(GetLastError(), std::system_category(), "Cannot open asset");
    int fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_RDONLY | _O_BINARY);
    if (fd < 0)
        CloseHandle(handle);
#else
    constexpr int flags = O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK;
    int fd = open(root.c_str(), flags | O_DIRECTORY);
    while (fd >= 0) {
        auto slash = path.find('/');
        auto part = std::string(path.substr(0, slash));
        int next = openat(fd, part.c_str(), flags | (slash == path.npos ? 0 : O_DIRECTORY));
        int error = errno;
        close(fd);
        fd = next;
        if (fd < 0) {
            errno = error;
            break;
        }
        if (slash == path.npos)
            break;
        path.remove_prefix(slash + 1);
    }
#endif
    if (fd < 0) {
        if (errno == ENOENT)
            return {nullptr, std::fclose};
        throw std::system_error(errno, std::generic_category(), "Cannot open asset");
    }
    struct stat info{};
    if (fstat(fd, &info) == 0 && S_ISREG(info.st_mode)) {
        if (auto file = fdopen(fd, "rb"))
            return {file, std::fclose};
    }
    close(fd);
    throw std::system_error(std::make_error_code(std::errc::invalid_argument),
                            "Invalid asset file");
}

static bool leaf(const std::filesystem::path &name) {
    return !name.empty() && !name.has_parent_path() && name != "." && name != ".." &&
           name.native().find(std::filesystem::path::value_type{}) == std::string::npos;
}
sys::Read Files::load(const std::filesystem::path &name, std::string &out) const {
    if (!leaf(name))
        return sys::Read::error;
    return sys::read_file(root / name, out);
}
bool Files::save(const std::filesystem::path &name, std::string_view bytes) const {
    return leaf(name) && sys::write_atomic(root / name, bytes);
}
} // namespace dfs
