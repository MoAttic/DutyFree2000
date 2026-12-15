// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_public.h"
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <unistd.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#endif

namespace dfs::sys {
Read read_file(const std::filesystem::path &path, std::string &out) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec))
        return ec == std::errc::no_such_file_or_directory ? Read::missing : Read::error;
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    auto size = input.tellg();
    if (size < 0 || !input.seekg(0)) return Read::error;
    std::string data(static_cast<size_t>(size), '\0');
    if (!input.read(data.data(), size)) return Read::error;
    out.swap(data);
    return Read::ok;
}

bool write_atomic(const std::filesystem::path &path, std::string_view bytes) {
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) return false;
#ifdef _WIN32
    wchar_t temp[MAX_PATH];
    auto parent = path.has_parent_path() ? path.parent_path() : std::filesystem::path(L".");
    if (!GetTempFileNameW(parent.c_str(), L"dfs", 0, temp)) return false;
    std::ofstream file(std::filesystem::path(temp), std::ios::binary);
    file.write(bytes.data(), bytes.size());
    file.close();
    if (file && MoveFileExW(temp, path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    DeleteFileW(temp);
    return false;
#else
    auto temp = path.string() + ".XXXXXX";
    int fd = mkstemp(temp.data());
    if (fd < 0) return false;
    bool ok = true;
    while (!bytes.empty()) {
        auto n = write(fd, bytes.data(), bytes.size());
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { ok = false; break; }
        bytes.remove_prefix(n);
    }
    if (ok) ok = fsync(fd) == 0;
    if (close(fd) == 0 && ok && std::rename(temp.c_str(), path.c_str()) == 0) return true;
    std::remove(temp.c_str());
    return false;
#endif
}
}
