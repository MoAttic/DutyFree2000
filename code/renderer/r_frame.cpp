// SPDX-License-Identifier: GPL-3.0-or-later
#include "r_public.h"
#include "sys/sys_diagnostics.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace dfs::renderer {
// Any positive size whose pixels match it. The count is checked in 64 bits so no size can wrap to a
// small count.
bool Frame::valid() const {
    if (size.w <= 0 || size.h <= 0) {
        return false;
    }
    const uint64_t count = uint64_t(size.w) * uint64_t(size.h);
    return count <= SIZE_MAX && pixels.size() == size_t(count);
}

namespace {
constexpr auto crc_table = [] {
    std::array<uint32_t, 256> table{};
    for (uint32_t i = 0; i < table.size(); ++i) {
        uint32_t c = i;
        for (int bit = 0; bit < 8; ++bit) {
            c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        }
        table[i] = c;
    }
    return table;
}();

uint32_t crc32_update(uint32_t crc, std::span<const uint8_t> data) {
    crc = ~crc;
    for (auto byte : data) {
        crc = crc_table[(crc ^ byte) & 255] ^ (crc >> 8);
    }
    return ~crc;
}

void put32(std::vector<uint8_t> &out, uint32_t value) {
    for (int shift = 24; shift >= 0; shift -= 8) {
        out.push_back(static_cast<uint8_t>(value >> shift));
    }
}

void chunk(FILE *file, const char (&type)[5], const std::vector<uint8_t> &data) {
    std::vector<uint8_t> header;
    put32(header, uint32_t(data.size()));
    header.insert(header.end(), type, type + 4);
    auto crc = crc32_update(0, std::span(header).subspan(4));
    (void)std::fwrite(header.data(), 1, header.size(), file);
    if (!data.empty()) {
        (void)std::fwrite(data.data(), 1, data.size(), file);
    }
    header.clear();
    put32(header, crc32_update(crc, data));
    (void)std::fwrite(header.data(), 1, header.size(), file);
}
} // namespace

static uint64_t count;
uint64_t captured() {
    return count;
}

bool capture(const char *path, Frame frame) {
    if (!path || !frame.valid()) {
        return false;
    }
    const auto [px, size] = frame;
    const auto [w, h] = size;
    FILE *f = std::fopen(path, "wb");
    if (!f) {
        return false;
    }
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    (void)std::fwrite(sig, 1, 8, f);
    std::vector<uint8_t> ihdr;
    put32(ihdr, static_cast<uint32_t>(w));
    put32(ihdr, static_cast<uint32_t>(h));
    ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});
    chunk(f, "IHDR", ihdr);

    // RGB scanlines with filter zero, stored in deflate blocks of at most 65535 bytes.
    std::vector<uint8_t> raw;
    raw.reserve(size_t(w * 3 + 1) * size_t(h));
    for (int y = 0; y < h; ++y) {
        raw.push_back(0);
        for (uint32_t c : px.subspan(size_t(y) * size_t(w), size_t(w))) {
            raw.push_back(static_cast<uint8_t>(c));
            raw.push_back(static_cast<uint8_t>(c >> 8));
            raw.push_back(static_cast<uint8_t>(c >> 16));
        }
    }
    std::vector<uint8_t> z{0x78, 0x01};
    z.reserve(raw.size() + 6 + 5 * ((raw.size() + 65534) / 65535));
    size_t pos = 0;
    uint32_t a = 1, b = 0;
    for (uint8_t v : raw) {
        a = (a + v) % 65521;
        b = (b + a) % 65521;
    }
    while (pos < raw.size()) {
        size_t n = std::min<size_t>(65535, raw.size() - pos);
        bool last = pos + n >= raw.size();
        z.push_back(last ? 1 : 0);
        z.push_back(static_cast<uint8_t>(n & 255));
        z.push_back(static_cast<uint8_t>(n >> 8));
        z.push_back(static_cast<uint8_t>(~n & 255));
        z.push_back(static_cast<uint8_t>((~n >> 8) & 255));
        z.insert(z.end(), raw.begin() + static_cast<std::ptrdiff_t>(pos),
                 raw.begin() + static_cast<std::ptrdiff_t>(pos + n));
        pos += n;
    }
    put32(z, (b << 16) | a);
    chunk(f, "IDAT", z);
    chunk(f, "IEND", {});
    bool failed = std::ferror(f);
    if (std::fclose(f) != 0 || failed) {
        return false;
    }
    ++count;
    return true;
}

void submit(uint64_t vsync, Frame frame) {
    if (!frame.valid()) {
        return;
    }
    const auto &diag = dfs::sys::diagnostics();
    static uint32_t saved;
    if (!diag.capture_dir.empty() && diag.capture_every > 0 && vsync % diag.capture_every == 0 &&
        saved < diag.capture_max) {
        const char *dir = diag.capture_dir.c_str();
        char name[40];
        (void)std::snprintf(name, sizeof name, "frame_%06llu.png", (unsigned long long)vsync);
        const auto path = std::filesystem::path(dir) / name;
        if (capture(path.string().c_str(), frame)) {
            ++saved;
        } else {
            (void)std::fprintf(stderr, "Cannot capture %s\n", path.string().c_str());
        }
    }
#if defined(TS_WITH_SDL) || defined(_WIN32) || defined(__ANDROID__)
    if (!diag.headless) {
        present(frame);
    }
#endif
}
} // namespace dfs::renderer
