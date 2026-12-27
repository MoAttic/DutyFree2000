// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_vu1.h"
#include "dfs_check.h"
#include <cassert>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr uint32_t kNopU = 0x2FFu;
constexpr uint32_t kNopL = 0x8000033Cu;
constexpr uint32_t kE = 0x40000000u;

void push_u32(std::vector<uint8_t> &out, uint32_t v) {
    for (int i = 0; i < 4; ++i)
        out.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
}

void push_u64(std::vector<uint8_t> &out, uint64_t v) {
    for (int i = 0; i < 8; ++i)
        out.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
}

} // namespace

int main() {
    test_begin();
    // Test MPG chunk unpacking.
    std::vector<uint8_t> first;
    push_u32(first, 0);
    push_u32(first, 0x4A000004u);
    first.resize(first.size() + 256 * 8, 0);

    std::vector<uint8_t> second;
    push_u32(second, 0);
    push_u32(second, 0x4A010104u);
    push_u64(second, 123);

    std::vector<uint8_t> both = first;
    both.insert(both.end(), second.begin(), second.end());
    auto [entry, payload] = df::vu1_unpack_upload(both);
    std::vector<uint8_t> expected_payload(256 * 8, 0);
    push_u64(expected_payload, 123);
    assert(entry == 4 && payload == expected_payload);

    {
        std::vector<uint8_t> bad = first;
        push_u32(bad, 0x4A010105u);
        push_u64(bad, 123);
        bool threw = false;
        try {
            (void)df::vu1_unpack_upload(bad);
        } catch (const std::exception &e) {
            threw = true;
            assert(std::string(e.what()).find("Noncontiguous") != std::string::npos);
        }
        assert(threw);
    }
    {
        std::vector<uint8_t> bad = second;
        bad.pop_back();
        bool threw = false;
        try {
            (void)df::vu1_unpack_upload(bad);
        } catch (const std::exception &e) {
            threw = true;
            assert(std::string(e.what()).find("Truncated") != std::string::npos);
        }
        assert(threw);
    }

    // Test decode and deterministic static generation.
    assert((df::vu1_decode_pair(kNopL, kE | kNopU) == std::array<uint32_t, 4>{63, 11, 64, 828}));
    assert(
        (df::vu1_decode_pair(kNopL, 0x80000000u | kNopU) == std::array<uint32_t, 4>{63, 11, 0, 0}));

    std::vector<uint8_t> data;
    push_u32(data, kNopL);
    push_u32(data, kE | kNopU);
    std::string source = df::vu1_generate({df::Vu1Program{"example", 7, data}});
    assert(source == df::vu1_generate({df::Vu1Program{"example", 7, data}}));
    assert(
        source.find("case 7: return pair<true, 0x8000033c, 0x400002ff, 0x3f, 0xb, 0x40, 0x33c>") !=
        std::string::npos);

    std::vector<uint8_t> doubled = data;
    doubled.insert(doubled.end(), data.begin(), data.end());
    std::string repeated = df::vu1_generate({df::Vu1Program{"example", 7, doubled}});
    assert(repeated.find("case 7:\n        case 8: return pair") != std::string::npos);
    size_t first_hit = repeated.find("return pair");
    assert(first_hit != std::string::npos &&
           repeated.find("return pair", first_hit + 1) == std::string::npos);

    bool threw = false;
    try {
        (void)df::vu1_generate({df::Vu1Program{"example", 2048, data}});
    } catch (const std::exception &e) {
        threw = true;
        assert(std::string(e.what()).find("Invalid VU1 program range") != std::string::npos);
    }
    assert(threw);
    return test_finish();
}
