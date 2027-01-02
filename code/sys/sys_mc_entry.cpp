// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_mc_entry.h"
#include "sys_mc_image.h"
#include <algorithm>
#include <cstring>
#include <ctime>

namespace dfs::sys::mc {
namespace {
/** Offset of the time zone of the console from UTC, in seconds. */
constexpr int64_t kConsoleZoneHours = 9, kSecondsPerHour = 3600;
constexpr int64_t kConsoleZoneSeconds = kConsoleZoneHours * kSecondsPerHour;
constexpr int kEpochYear = 1900;
/** Offsets of the time stamp fields, in bytes. */
constexpr unsigned kStampMinute = 2, kStampHour = 3, kStampDay = 4, kStampMonth = 5, kStampYear = 6;

/** Applies one path part to the working path, and tells whether the part is acceptable. */
bool apply_part(std::string &out, const std::string &part) {
    if (part == "..") {
        out = parent_path(out);
    } else if (!part.empty() && part != ".") {
        if (part.size() > kNameBytes) {
            return false;
        }
        if (out != "/") {
            out += '/';
        }
        out += part;
    }
    return true;
}
} // namespace

std::string name_of(const uint8_t *p) {
    auto s = reinterpret_cast<const char *>(p + kEntryNameOffset);
    return {s, strnlen(s, kNameBytes)};
}

void stamp(uint8_t *p) {
    const auto t = std::time(nullptr) + static_cast<std::time_t>(kConsoleZoneSeconds);
    std::tm now{};
#ifdef _WIN32
    gmtime_s(&now, &t);
#else
    gmtime_r(&t, &now);
#endif
    p[0] = 0;
    p[1] = static_cast<uint8_t>(now.tm_sec);
    p[kStampMinute] = static_cast<uint8_t>(now.tm_min);
    p[kStampHour] = static_cast<uint8_t>(now.tm_hour);
    p[kStampDay] = static_cast<uint8_t>(now.tm_mday);
    p[kStampMonth] = static_cast<uint8_t>(now.tm_mon + 1);
    put16(p + kStampYear, static_cast<unsigned>(now.tm_year + kEpochYear));
}

void init_entry(uint8_t *p, unsigned mode, const std::string &leaf, unsigned cluster,
                unsigned length) {
    std::memset(p, 0, kPageDataBytes);
    put16(p, mode);
    put(p + kEntryLengthOffset, length);
    stamp(p + kEntryCreatedOffset);
    put(p + kEntryClusterOffset, cluster);
    std::memcpy(p + kEntryModifiedOffset, p + kEntryCreatedOffset, kStampBytes);
    std::copy(leaf.begin(), leaf.end(), p + kEntryNameOffset);
}

bool matches(std::string_view pattern, std::string_view value) {
    size_t p = 0, v = 0, star = std::string_view::npos, retry = 0;
    while (v < value.size()) {
        const auto fits = [&] { return pattern[p] == '?' || pattern[p] == value[v]; };
        if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            retry = v;
        } else if (p < pattern.size() && fits()) {
            ++p;
            ++v;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            v = ++retry;
        } else {
            return false;
        }
    }
    return pattern.find_first_not_of('*', p) == std::string_view::npos;
}

std::string parent_path(const std::string &path) {
    return path.substr(0, std::max<size_t>(1, path.rfind('/')));
}

std::string leaf_name(const std::string &path) {
    return path.substr(path.rfind('/') + 1);
}

std::string resolve_path(const std::string &cwd, const std::string &path) {
    if (path.empty() || path.find_first_of("\\:") != std::string::npos ||
        path.find('\0') != std::string::npos) {
        return {};
    }
    std::string out = path.front() == '/' ? "/" : cwd;
    for (size_t pos = 0; pos < path.size();) {
        auto slash = path.find('/', pos);
        if (!apply_part(out, path.substr(pos, slash - pos))) {
            return {};
        }
        if (slash == std::string::npos) {
            break;
        }
        pos = slash + 1;
    }
    return out.size() < kPathLimitBytes ? out : std::string{};
}
} // namespace dfs::sys::mc
