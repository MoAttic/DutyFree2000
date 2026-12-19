// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_elf.h"
#include "df_recomp.h"
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <zlib.h>

namespace fs = std::filesystem;

int main(int argc, char **argv) {
    assert(argc >= 2);
    fs::path work = fs::temp_directory_path() / "df-capture-test";
    fs::remove_all(work);
    fs::create_directories(work);

    setenv("TS_CAPTURE", work.c_str(), 1);
    setenv("TS_CAPTURE_EVERY", "2", 1);
    setenv("TS_CAPTURE_MAX", "1", 1);
    unsetenv("TS_WINDOW");

    auto res = df::run_process({argv[1]});
    assert(res.exit_code == 0);

    std::vector<fs::path> entries;
    for (const auto &ent : fs::directory_iterator(work))
        entries.push_back(ent.path());
    fs::path image = work / "frame_000002.png";
    assert(entries.size() == 1 && entries[0] == image);

    std::ifstream in(image, std::ios::binary);
    std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)),
                              std::istreambuf_iterator<char>());
    static constexpr uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    assert(data.size() > 8 && std::memcmp(data.data(), sig, 8) == 0);

    size_t offset = 8;
    std::string last_kind;
    std::vector<uint8_t> compressed;
    while (offset < data.size()) {
        uint32_t len = df::read_u32_be(&data[offset]);
        std::string kind(reinterpret_cast<const char *>(&data[offset + 4]), 4);
        size_t end = offset + 8 + len;
        assert(end + 4 <= data.size());
        uint32_t got_crc = static_cast<uint32_t>(crc32(0L, &data[offset + 4], 4 + len));
        assert(got_crc == df::read_u32_be(&data[end]));
        const uint8_t *payload = &data[offset + 8];
        if (kind == "IHDR") {
            assert(len == 13 && df::read_u32_be(payload) == 640 &&
                   df::read_u32_be(payload + 4) == 448);
            assert(payload[8] == 8 && payload[9] == 2 && payload[10] == 0 && payload[11] == 0 &&
                   payload[12] == 0);
        } else if (kind == "IDAT") {
            compressed.insert(compressed.end(), payload, payload + len);
        }
        last_kind = kind;
        offset = end + 4;
    }
    assert(last_kind == "IEND" && offset == data.size());

    size_t stride = 1 + 640 * 3;
    std::vector<uint8_t> raw(448 * stride);
    uLongf raw_len = static_cast<uLongf>(raw.size());
    assert(uncompress(raw.data(), &raw_len, compressed.data(),
                      static_cast<uLong>(compressed.size())) == Z_OK);
    assert(raw_len == raw.size());
    for (uint32_t y = 0; y < 448; ++y) {
        assert(raw[y * stride] == 0);
        uint8_t blue = static_cast<uint8_t>(y & 31u);
        uint8_t want_b = static_cast<uint8_t>((blue << 3) | (blue >> 2));
        for (uint32_t x = 0; x < 640; ++x) {
            size_t idx = y * stride + 1 + x * 3;
            assert(raw[idx + 0] == 0 && raw[idx + 1] == 0 && raw[idx + 2] == want_b);
        }
    }

    fs::remove_all(work);
    return 0;
}
