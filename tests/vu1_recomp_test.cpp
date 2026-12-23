// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "vu/vu1_compiled.h"
#include <bit>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

static std::vector<std::vector<uint8_t>> packets;

void gif_write(const uint8_t *data, uint32_t nqw, int path) {
    if (path != 1)
        std::abort();
    packets.emplace_back(data, data + nqw * 16);
}
uint32_t vif1_top() {
    return 64;
}
uint32_t vif1_itop() {
    return 32;
}
void vif1_set_tpc(uint32_t) {}

static VU1 fixture(unsigned profile) {
    VU1 v;
    vu1_reset(&v);
    v.top = vif1_top();
    v.itop = vif1_itop();
    v.status = 0x440;
    v.clip = 0x123456;
    v.mac = 0x25;
    v.r = 0x3F812345;
    for (unsigned reg = 1; reg < 32; ++reg)
        for (unsigned lane = 0; lane < 4; ++lane) {
            float f = float(int(reg * (lane + 1) % 11) - 5) / 4;
            v.vf[reg][lane] = std::bit_cast<uint32_t>(profile ? f : -f);
        }
    for (unsigned reg = 1; reg < 16; ++reg)
        v.vi[reg] = profile ? 65535 : reg;
    for (unsigned i = 0; i < sizeof v.data; i += 16) {
        const uint32_t qword[4] = {0x8000, 0, 0, profile ? i : 0};
        std::memcpy(v.data + i, qword, sizeof qword);
    }
    return v;
}

static bool compare(const VU1 &input, uint32_t pc, uint64_t limit, bool expected_match) {
    VU1 interp, compiled;
    std::memcpy(&interp, &input, sizeof interp);
    std::memcpy(&compiled, &input, sizeof compiled);
    packets.clear();
    vu1_execute(&interp, pc, limit);
    auto reference = packets;
    packets.clear();
    const bool matched = vu1_execute_compiled(&compiled, pc, limit);
    if (matched == expected_match && std::memcmp(&interp, &compiled, sizeof interp) == 0 &&
        packets == reference)
        return true;
    std::fprintf(stderr, "VU1 mismatch at entry %u with pair limit %llu\n", pc,
                 (unsigned long long)limit);
    return false;
}

static bool replay(const char *path) {
    std::ifstream file(path, std::ios::binary);
    const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(file), {}};
    VU1 v;
    vu1_reset(&v);
    if (bytes.size() != sizeof v.micro + sizeof v.data + 16)
        return false;
    std::memcpy(v.micro, bytes.data(), sizeof v.micro);
    std::memcpy(v.data, bytes.data() + sizeof v.micro, sizeof v.data);
    uint32_t header[4];
    std::memcpy(header, bytes.data() + sizeof v.micro + sizeof v.data, sizeof header);
    v.top = header[1];
    v.itop = header[2];
    return compare(v, header[0], 2000000, true);
}

static int test_main(int argc, char **argv) {
    if (argc < 2)
        return 2;
    const bool synthetic = std::strcmp(argv[1], "synthetic") == 0;
    if (vu1_compiled_programs.size() != (synthetic ? 1 : 16))
        return 1;
    unsigned compared = 0;
    for (unsigned profile = 0; profile < 2; ++profile) {
        VU1 v = fixture(profile);
        // Test the disc's complete upload image and each program loaded on its own.
        if (!synthetic && profile == 0)
            for (const auto &p : vu1_compiled_programs)
                std::memcpy(v.micro + p.entry * 8, p.words.data(), p.words.size_bytes());
        for (const auto &p : vu1_compiled_programs) {
            VU1 input = v;
            std::memcpy(input.micro + p.entry * 8, p.words.data(), p.words.size_bytes());
            if (!compare(input, p.entry, 4096, true))
                return 1;
            ++compared;
            for (uint32_t pc = p.entry; pc - p.entry < p.words.size(); ++pc) {
                if (!compare(input, pc, 2, true))
                    return 1;
                ++compared;
            }
            if (synthetic) {
                const uint32_t next = p.entry + p.words.size();
                const uint64_t delay = 0x000002ff10050007ull;
                std::memcpy(input.micro + next * 8, &delay, sizeof delay);
                if (!compare(input, next - 1, 2, true))
                    return 1;
            }
            input.micro[p.entry * 8] ^= 1;
            if (!compare(input, p.entry, 1, false))
                return 1;
        }
    }
    for (int i = 2; i < argc; ++i)
        if (!replay(argv[i]))
            return 1;
    std::printf("VU1 Stage C %s: %u equivalent runs and %d equivalent captures\n", argv[1],
                compared, argc - 2);
    return 0;
}

int main(int argc, char **argv) {
    test_begin();
    const int status = test_main(argc, argv);
    return test_finish() != 0 ? 1 : status;
}
