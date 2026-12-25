// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "vu/vu1_exec.h"
#include <array>
#include <bit>
#include <chrono>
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

/** A repeatable stream of the floats the VU1 treats specially, mixed with random bits. */
static uint32_t special_word(uint32_t &seed) {
    static constexpr std::array<uint32_t, 16> kSpecials = {
        0x7FC00000, 0xFFC00001, 0x7F800000, 0xFF800000, 0x00000001, 0x807FFFFF,
        0x7F7FFFFF, 0xFF7FFFFF, 0x00800000, 0x80800000, 0x00000000, 0x80000000,
        0x3F800000, 0xBF800000, 0x5F000000, 0x1F000000};
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return (seed & 0x300u) ? kSpecials[seed & 15u] : seed;
}

/** A state of special values. Odd seeds hold both sticky bits, so the flags are deferred. */
static VU1 special_fixture(uint32_t seed) {
    VU1 v = fixture(0);
    v.status = (seed & 1u) ? 0xC0u : 0u;
    uint32_t s = seed * 2654435761u + 1u;
    for (unsigned reg = 1; reg < 32; ++reg)
        for (unsigned lane = 0; lane < 4; ++lane)
            v.vf[reg][lane] = special_word(s);
    for (unsigned lane = 0; lane < 4; ++lane)
        v.acc[lane] = special_word(s);
    v.q = std::bit_cast<float>(special_word(s));
    v.i_reg = std::bit_cast<float>(special_word(s));
    for (unsigned i = 0; i < sizeof v.data; i += 4) {
        const uint32_t word = special_word(s);
        std::memcpy(v.data + i, &word, sizeof word);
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

/** Time the interpreter and the compiled path on the trusted route the shim takes. */
static void bench() {
    constexpr int kRuns = 20000;
    for (const auto &p : vu1_compiled_programs) {
        VU1 input = fixture(1);
        std::memcpy(input.micro + p.entry * 8, p.words.data(), p.words.size_bytes());
        vu1x::decode_trusted(input.micro);
        for (int interp = 1; interp >= 0; --interp) {
            VU1 v;
            std::memcpy(&v, &input, sizeof v);
            const auto start = std::chrono::steady_clock::now();
            for (int i = 0; i < kRuns; ++i) {
                vu1x::run_trusted(&v, p.entry, 4096, interp != 0);
                packets.clear();
            }
            const std::chrono::duration<double, std::nano> took =
                std::chrono::steady_clock::now() - start;
            std::printf("bench %zu pairs %s: %.1f ns per run, %.2f ns per pair\n", p.words.size(),
                        interp ? "interpreter" : "compiled", took.count() / kRuns,
                        took.count() / static_cast<double>(v.instructions));
        }
    }
}

static int test_main(int argc, char **argv) {
    if (argc < 2)
        return 2;
    // The harness run takes every seed of special values. The unit run takes one of each flag mode.
    const bool every_seed = std::strcmp(argv[1], "heavy") == 0;
    const bool synthetic = every_seed || std::strcmp(argv[1], "synthetic") == 0;
    const uint32_t seeds = every_seed ? 8 : 2;
    if (vu1_compiled_programs.size() != (synthetic ? 2 : 16))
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
    // Every pair of every program, alone and as the start of a long run, over special values.
    for (uint32_t seed = 0; synthetic && seed < seeds; ++seed) {
        VU1 v = special_fixture(seed);
        for (const auto &p : vu1_compiled_programs) {
            VU1 input = v;
            std::memcpy(input.micro + p.entry * 8, p.words.data(), p.words.size_bytes());
            for (uint32_t pc = p.entry; pc - p.entry < p.words.size(); ++pc) {
                if (!compare(input, pc, 1, true) || !compare(input, pc, 4096, true))
                    return 1;
                compared += 2;
            }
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
    // Timing runs outside the unit test budget and is not registered with CTest.
    if (argc == 2 && std::strcmp(argv[1], "bench") == 0) {
        bench();
        return 0;
    }
    test_begin();
    if (argc == 2 && std::strcmp(argv[1], "heavy") == 0) {
        test_disarm();
    }
    const int status = test_main(argc, argv);
    return test_finish() != 0 ? 1 : status;
}
