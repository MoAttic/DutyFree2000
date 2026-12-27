// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_public.h"
#ifdef _WIN32
#include <windows.h>
#endif

namespace dfs::sys {
#ifdef _WIN32
namespace {
/** The most wide characters a Windows path holds with the long path prefix. */
constexpr size_t kWindowsPathChars = 32768;
} // namespace
#endif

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
