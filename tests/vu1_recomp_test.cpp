// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "vu/vu1_exec.h"
#include "vu1_fuzz.h"
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

static std::vector<std::vector<uint8_t>> packets;
/** The digest of every compared run, folded only in the digest mode. */
static uint64_t digest = vu1test::kDigestSeed;
static bool digest_runs = false;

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

/** A state of special values. Odd seeds hold both sticky bits, so the flags are deferred. */
static VU1 special_fixture(uint32_t seed) {
    VU1 v = fixture(0);
    v.status = (seed & 1u) ? 0xC0u : 0u;
    uint32_t s = seed * 2654435761u + 1u;
    for (unsigned reg = 1; reg < 32; ++reg)
        for (unsigned lane = 0; lane < 4; ++lane)
            v.vf[reg][lane] = vu1test::special_word(s, true);
    for (unsigned lane = 0; lane < 4; ++lane)
        v.acc[lane] = vu1test::special_word(s, true);
    v.q = std::bit_cast<float>(vu1test::special_word(s, true));
    v.i_reg = std::bit_cast<float>(vu1test::special_word(s, true));
    for (unsigned i = 0; i < sizeof v.data; i += 4) {
        const uint32_t word = vu1test::special_word(s, true);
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
    if (digest_runs)
        digest = vu1test::hash_run(digest, interp, reference);
    if (matched == expected_match && std::memcmp(&interp, &compiled, sizeof interp) == 0 &&
        packets == reference)
        return true;
    std::fprintf(stderr, "VU1 mismatch at entry %u with pair limit %llu\n", pc,
                 (unsigned long long)limit);
    return false;
}

/**
 * Run random programs through the checked and the trusted interpreter, which must agree, and fold
 * every final state and packet into one digest.
 */
static bool fuzz(uint32_t seeds, bool non_finite, uint64_t &out) {
    out = vu1test::kDigestSeed;
    for (uint32_t seed = 0; seed < seeds; ++seed) {
        const VU1 input = vu1test::fuzz_machine(seed, non_finite);
        VU1 checked, trusted;
        std::memcpy(&checked, &input, sizeof checked);
        std::memcpy(&trusted, &input, sizeof trusted);
        packets.clear();
        vu1_execute(&checked, 0, 512);
        const auto reference = packets;
        packets.clear();
        vu1x::decode_trusted(trusted.micro);
        vu1x::run_trusted(&trusted, 0, 512, true);
        if (std::memcmp(&checked, &trusted, sizeof checked) != 0 || packets != reference) {
            std::fprintf(stderr, "VU1 trusted run differs at seed %u\n", seed);
            return false;
        }
        out = vu1test::hash_run(out, checked, reference);
    }
    packets.clear();
    return true;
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

/**
 * Time the interpreter and the compiled path on the trusted route the shim takes. The best of many
 * short rounds is the time of a round that nothing else on the host disturbed.
 */
static void bench() {
    constexpr int kRuns = 100, kRounds = 600;
    for (const auto &p : vu1_compiled_programs) {
        VU1 input = vu1test::bench_machine();
        std::memcpy(input.micro + p.entry * 8, p.words.data(), p.words.size_bytes());
        vu1x::decode_trusted(input.micro);
        for (int interp = 1; interp >= 0; --interp) {
            double best = 1e30;
            uint64_t pairs = 0;
            for (int round = 0; round < kRounds; ++round) {
                VU1 v;
                std::memcpy(&v, &input, sizeof v);
                const auto start = std::chrono::steady_clock::now();
                for (int i = 0; i < kRuns; ++i) {
                    vu1x::run_trusted(&v, p.entry, 4096, interp != 0);
                    packets.clear();
                }
                const std::chrono::duration<double, std::nano> took =
                    std::chrono::steady_clock::now() - start;
                best = std::min(best, took.count() / static_cast<double>(v.instructions));
                pairs = v.instructions / kRuns;
            }
            std::printf("bench %zu pairs %s: %llu pairs per run, %.2f ns per pair\n",
                        p.words.size(), interp ? "interpreter" : "compiled",
                        static_cast<unsigned long long>(pairs), best);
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
    if (synthetic) {
        uint64_t random = 0;
        if (!fuzz(48, false, random))
            return 1;
        CHECK(random == vu1test::kRandomDigest);
    }
    return 0;
}

/** Print the digests of the long run, which two builds of the VU1 must agree on. */
static int long_digest() {
    char synthetic[] = "synthetic";
    char *argv[] = {synthetic, synthetic, nullptr};
    digest_runs = true;
    uint64_t finite = 0, random = 0, all = 0;
    if (test_main(2, argv) != 0 || !fuzz(48, false, finite) || !fuzz(256, false, random) ||
        !fuzz(20000, true, all))
        return 1;
    std::printf("VU1 digests: runs %016llx, pinned %016llx, finite %016llx, all %016llx\n",
                static_cast<unsigned long long>(digest), static_cast<unsigned long long>(finite),
                static_cast<unsigned long long>(random), static_cast<unsigned long long>(all));
    return 0;
}

int main(int argc, char **argv) {
    // Timing runs outside the unit test budget and is not registered with CTest.
    if (argc == 2 && std::strcmp(argv[1], "bench") == 0) {
        bench();
        return 0;
    }
    // The long run over every special value, to compare two builds of the VU1 by its digest.
    if (argc == 2 && std::strcmp(argv[1], "digest") == 0)
        return long_digest();
    test_begin();
    if (argc == 2 && std::strcmp(argv[1], "heavy") == 0) {
        test_disarm();
    }
    const int status = test_main(argc, argv);
    return test_finish() != 0 ? 1 : status;
}
