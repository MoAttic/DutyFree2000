// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_recomp.h"
#include <cassert>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

static void put16(std::vector<uint8_t> &b, size_t off, uint16_t v) {
    b[off] = static_cast<uint8_t>(v & 0xFFu);
    b[off + 1] = static_cast<uint8_t>(v >> 8);
}

static void put32(std::vector<uint8_t> &b, size_t off, uint32_t v) {
    for (int i = 0; i < 4; ++i)
        b[off + i] = static_cast<uint8_t>((v >> (i * 8)) & 0xFFu);
}

int main(int argc, char **argv) {
    assert(argc >= 2);
    std::string exe = argv[1];

    std::vector<uint8_t> header(52, 0);
    const uint8_t ident[7] = {0x7f, 'E', 'L', 'F', 1, 1, 1};
    std::memcpy(header.data(), ident, sizeof ident);
    put16(header, 16, 2);
    put16(header, 18, 8);
    put32(header, 20, 1);
    put32(header, 24, 4);
    put32(header, 28, 52);
    put16(header, 40, 52);
    put16(header, 42, 32);
    put16(header, 44, 1);

    std::vector<uint8_t> segment(32, 0);
    put32(segment, 0, 1);
    put32(segment, 4, 84);
    put32(segment, 8, 4);
    put32(segment, 12, 4);
    put32(segment, 16, 1);
    put32(segment, 20, 1);
    put32(segment, 24, 5);
    put32(segment, 28, 4);

    auto concat = [](const std::vector<uint8_t> &a, const std::vector<uint8_t> &b,
                     const std::string &tail) {
        std::vector<uint8_t> out = a;
        out.insert(out.end(), b.begin(), b.end());
        out.insert(out.end(), tail.begin(), tail.end());
        return out;
    };

    fs::path work = fs::temp_directory_path() / "df-boot-runner-test";
    fs::remove_all(work);
    fs::create_directories(work);
    fs::path prog = work / "program.elf";

    std::vector<std::pair<std::vector<uint8_t>, int>> cases = {
        {concat(header, segment, "*"), 0},
        {concat(header, segment, "?"), 3},
        {concat(header, segment, ""), 1},
        {header, 1},
        {{}, 1},
    };
    for (const auto &[data, expected_code] : cases) {
        std::ofstream out(prog, std::ios::binary);
        out.write(reinterpret_cast<const char *>(data.data()),
                  static_cast<std::streamsize>(data.size()));
        out.close();
        auto r = df::run_process({exe, prog.filename().string()}, work);
        assert(r.exit_code == expected_code);
    }
    assert(df::run_process({exe}, work).exit_code == 2);
    fs::remove_all(work);
    return 0;
}
