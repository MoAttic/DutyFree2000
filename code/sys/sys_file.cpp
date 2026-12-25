// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_public.h"
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <unistd.h>
#ifdef _WIN32
#include <io.h>
#include <windows.h>
#endif

namespace dfs::sys {
namespace {
#ifdef _WIN32
/** The most wide characters a Windows path holds with the long path prefix. */
constexpr size_t kWindowsPathChars = 32768;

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

/** Finds the folder of the running program through the host's own query. */
std::filesystem::path executable_dir() {
#ifdef _WIN32
    std::wstring path(kWindowsPathChars, 0);
    auto length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!length || length == path.size())
        return {};
    path.resize(length);
    return std::filesystem::path(path).parent_path();
#elif defined(__ANDROID__)
    return {};
#else
    std::error_code ec;
    auto exe = std::filesystem::canonical("/proc/self/exe", ec);
    return ec ? std::filesystem::path{} : exe.parent_path();
#endif
}

/** Recognizes a portable install by the marker beside the program or one level above it. */
std::filesystem::path resolve_portable_dir(const std::filesystem::path &base_dir) {
    if (base_dir.empty()) {
        return {};
    }
    std::error_code ec;
    if (std::filesystem::is_regular_file(base_dir / "portable.txt", ec)) {
        return base_dir;
    }
    // Shimmy marks the selected folder. Each edition runs one level below it.
    if (std::filesystem::is_regular_file(base_dir / "version.json", ec) &&
        std::filesystem::is_regular_file(base_dir.parent_path() / "portable.txt", ec)) {
        return base_dir;
    }
    return {};
}

/** Prefers the portable folder over the system folder. */
std::filesystem::path resolve_preferences_dir(const std::filesystem::path &exe_dir,
                                              const std::filesystem::path &system_dir) {
    if (auto portable = resolve_portable_dir(exe_dir); !portable.empty()) {
        return portable;
    }
    return system_dir;
}
} // namespace dfs::sys
