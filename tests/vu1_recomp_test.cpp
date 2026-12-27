// SPDX-License-Identifier: GPL-3.0-or-later
// The compiled VU1 programs against the checked interpreter, on synthetic programs built into the
// test. The packet sink and the VIF registers are fakes.
#include "dfs_check.h"
#include "vu/vu1_exec.h"
#include "vu1_fuzz.h"
#include <array>
#include <bit>
#include <cstdlib>
#include <cstring>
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
    const auto reference = packets;
    packets.clear();
    const bool matched = vu1_execute_compiled(&compiled, pc, limit);
    if (matched == expected_match && std::memcmp(&interp, &compiled, sizeof interp) == 0 &&
        packets == reference)
        return true;
    std::fprintf(stderr, "VU1 mismatch at entry %u with pair limit %llu\n", pc,
                 (unsigned long long)limit);
    return false;
}

/** A state with one program loaded at its entry, so each program also runs on its own. */
static VU1 loaded(const VU1 &state, const VU1CompiledProgram &p) {
    VU1 v = state;
    std::memcpy(v.micro + p.entry * 8, p.words.data(), p.words.size_bytes());
    return v;
}

static void runs_whole_programs_as_the_interpreter_does() {
    for (unsigned profile = 0; profile < 2; ++profile)
        for (const auto &p : vu1_compiled_programs)
            CHECK(compare(loaded(fixture(profile), p), p.entry, 4096, true));
}

static void resumes_at_every_pair_of_a_program() {
    for (unsigned profile = 0; profile < 2; ++profile)
        for (const auto &p : vu1_compiled_programs) {
            const VU1 input = loaded(fixture(profile), p);
            for (uint32_t pc = p.entry; pc - p.entry < p.words.size(); ++pc)
                CHECK(compare(input, pc, 2, true));
        }
}

static void keeps_the_delay_slot_past_the_end_of_a_program() {
    constexpr uint64_t kDelayPair = 0x000002ff10050007ull;
    for (unsigned profile = 0; profile < 2; ++profile)
        for (const auto &p : vu1_compiled_programs) {
            VU1 input = loaded(fixture(profile), p);
            const uint32_t next = p.entry + p.words.size();
            std::memcpy(input.micro + next * 8, &kDelayPair, sizeof kDelayPair);
            CHECK(compare(input, next - 1, 2, true));
        }
}

static void interprets_changed_micro_memory() {
    for (const auto &p : vu1_compiled_programs) {
        VU1 input = loaded(fixture(0), p);
        input.micro[p.entry * 8] ^= 1;
        CHECK(compare(input, p.entry, 1, false));
    }
}

/** Every pair of every program, alone and as the start of a long run. */
static void matches_over_special_values() {
    constexpr uint32_t kSeeds = 2; // one of each flag mode
    for (uint32_t seed = 0; seed < kSeeds; ++seed)
        for (const auto &p : vu1_compiled_programs) {
            const VU1 input = loaded(special_fixture(seed), p);
            for (uint32_t pc = p.entry; pc - p.entry < p.words.size(); ++pc) {
                CHECK(compare(input, pc, 1, true));
                CHECK(compare(input, pc, 4096, true));
            }
        }
}

/**
 * Random programs through the checked and the trusted interpreter, which must agree, with every
 * final state and packet folded into the pinned digest.
 */
static void trusted_interpreter_matches_the_checked_one() {
    constexpr uint32_t kSeeds = 48;
    uint64_t digest = vu1test::kDigestSeed;
    for (uint32_t seed = 0; seed < kSeeds; ++seed) {
        const VU1 input = vu1test::fuzz_machine(seed, false);
        VU1 checked, trusted;
        std::memcpy(&checked, &input, sizeof checked);
        std::memcpy(&trusted, &input, sizeof trusted);
        packets.clear();
        vu1_execute(&checked, 0, 512);
        const auto reference = packets;
        packets.clear();
        vu1x::decode_trusted(trusted.micro);
        vu1x::run_trusted(&trusted, 0, 512, true);
        CHECK(std::memcmp(&checked, &trusted, sizeof checked) == 0 && packets == reference);
        digest = vu1test::hash_run(digest, checked, reference);
    }
    CHECK(digest == vu1test::kRandomDigest);
}

int main() {
    test_begin();
    CHECK(vu1_compiled_programs.size() == 2);
    runs_whole_programs_as_the_interpreter_does();
    resumes_at_every_pair_of_a_program();
    keeps_the_delay_slot_past_the_end_of_a_program();
    interprets_changed_micro_memory();
    matches_over_special_values();
    trusted_interpreter_matches_the_checked_one();
    return test_finish();
}
