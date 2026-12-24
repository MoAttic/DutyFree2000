// SPDX-License-Identifier: GPL-3.0-or-later
// Readers of the text the game prints: the GPU time of a telemetry line and the named counters.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string_view>

namespace dfs::test {
/** What a report said about the GPU time. */
enum class GpuReading { Missing, Unavailable, Value };
/** The p99 of the GPU time a telemetry line holds, when it holds one. */
struct GpuP99 {
    GpuReading reading = GpuReading::Missing;
    double ms = 0;
};

/** Reads the GPU time of one telemetry line: the p99 in milliseconds, the word unavailable when
 *  the device has no timer, or missing when the line has no GPU part. */
inline GpuP99 parse_gpu_p99(const char *line) {
    constexpr std::string_view kTag = "gpu_ms";
    constexpr std::string_view kNone = "unavailable";
    constexpr std::string_view kKey = "p99=";
    const char *tag = std::strstr(line, kTag.data());
    if (!tag) {
        return {};
    }
    tag += kTag.size();
    while (*tag == ' ') {
        ++tag;
    }
    if (!std::strncmp(tag, kNone.data(), kNone.size())) {
        return {GpuReading::Unavailable, 0};
    }
    const char *key = std::strstr(tag, kKey.data());
    return key ? GpuP99{GpuReading::Value, std::strtod(key + kKey.size(), nullptr)} : GpuP99{};
}

/** Reads a named counter out of report text, as name followed by an equals sign, a colon or
 *  spaces and then the number. False when the report never names it. */
inline bool parse_counter(const char *text, const char *name, uint64_t &value) {
    const char *at = std::strstr(text, name);
    if (!at) {
        return false;
    }
    at += std::strlen(name);
    while (*at == '=' || *at == ':' || *at == ' ') {
        ++at;
    }
    if (*at < '0' || *at > '9') {
        return false;
    }
    value = std::strtoull(at, nullptr, 10);
    return true;
}
} // namespace dfs::test
