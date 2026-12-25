// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_vu1.h"
#include <cassert>
#include <cstdint>
#include <fstream>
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

std::vector<uint8_t> synthetic_image() {
    std::vector<std::pair<uint32_t, uint32_t>> pairs;
    uint32_t operands = (15u << 21) | (2u << 16) | (1u << 11);
    for (uint32_t opcode = 0; opcode < 0x30u; ++opcode) {
        pairs.emplace_back(kNopL, operands | (1u << 6) | opcode);
    }
    for (uint32_t form = 0; form < 12u; ++form) {
        for (uint32_t group = 0; group < 4u; ++group) {
            pairs.emplace_back(kNopL, operands | (form << 6) | 0x3Cu | group);
        }
    }
    pairs.emplace_back(0x40000000u, 0x80000000u | operands | (1u << 6) | 0x1Eu);

    uint32_t upper = operands | (1u << 6) | 0x28u;
    std::vector<uint32_t> primaries = {0, 1, 4, 5, 8, 9};
    for (uint32_t p = 0x10; p < 0x19; ++p)
        primaries.push_back(p);
    primaries.insert(primaries.end(), {0x1A, 0x1B, 0x1C});
    for (uint32_t p : primaries)
        pairs.emplace_back((p << 25) | operands, upper);

    std::vector<uint32_t> specials = {0x0F0, 0x0F1, 0x072, 0x0F4, 0x0F5, 0x33C, 0x33D};
    for (uint32_t s = 0x37C; s < 0x380; ++s)
        specials.push_back(s);
    for (uint32_t s = 0x3BC; s < 0x3C0; ++s)
        specials.push_back(s);
    for (uint32_t s = 0x3FC; s < 0x400; ++s)
        specials.push_back(s);
    for (uint32_t s = 0x43C; s < 0x440; ++s)
        specials.push_back(s);
    specials.insert(specials.end(), {0x67C, 0x6BC, 0x6BD, 0x6FC});
    for (uint32_t s = 0x73C; s < 0x740; ++s)
        specials.push_back(s);
    for (uint32_t s = 0x77C; s < 0x77F; ++s)
        specials.push_back(s);
    for (uint32_t s = 0x7BC; s < 0x7C0; ++s)
        specials.push_back(s);
    for (uint32_t s = 0x7FC; s < 0x7FF; ++s)
        specials.push_back(s);
    for (uint32_t s : specials)
        pairs.emplace_back(0x80000000u | operands | s, upper);

    for (uint32_t p : {0x20u, 0x21u, 0x28u, 0x29u, 0x2Cu, 0x2Du, 0x2Eu, 0x2Fu}) {
        pairs.emplace_back((p << 25) | (2u << 16) | (1u << 11), kNopU);
        pairs.emplace_back(kNopL, kNopU);
    }
    for (uint32_t p : {0x24u, 0x25u}) {
        uint32_t target = static_cast<uint32_t>(pairs.size()) + 3u;
        pairs.emplace_back(0x10010000u | target, kNopU);
        pairs.emplace_back((p << 25) | (2u << 16) | (1u << 11), kNopU);
        pairs.emplace_back(0x10030001u, kNopU);
    }
    pairs.emplace_back(kNopL, kE | kNopU);
    pairs.emplace_back(0x10040001u, kNopU);
    pairs.emplace_back(kNopL, kNopU);
    pairs.emplace_back(0x40000000u, kE | kNopU);

    std::vector<uint8_t> out;
    out.reserve(pairs.size() * 8);
    for (const auto &[lo, hi] : pairs) {
        push_u32(out, lo);
        push_u32(out, hi);
    }
    return out;
}

/** A vertex loop of the shape a game runs: transform, clip, divide, convert and store. */
std::vector<uint8_t> loop_image() {
    constexpr uint32_t kAll = 15u << 21, kSpecial = 0x40u << 25;
    const auto reg = [](uint32_t ft, uint32_t fs) { return (ft << 16) | (fs << 11); };
    const std::vector<std::pair<uint32_t, uint32_t>> pairs = {
        {(0x08u << 25) | reg(1, 0), kNopU},
        {(0x08u << 25) | reg(2, 0) | 256u, kNopU},
        {(0x08u << 25) | reg(3, 0) | 64u, kNopU},
        {kSpecial | kAll | reg(10, 1) | 0x37Cu, kNopU},                       // LQI
        {kNopL, kAll | reg(10, 1) | 0x1BCu},                                  // MULAx
        {kNopL, kAll | reg(10, 2) | 0x0BDu},                                  // MADDAy
        {kNopL, kAll | reg(10, 3) | 0x0BEu},                                  // MADDAz
        {kNopL, kAll | reg(0, 4) | (11u << 6) | 0x0Bu},                       // MADDw
        {kSpecial | kAll | reg(11, 0) | 0x3BCu, kAll | reg(11, 11) | 0x1FFu}, // DIV and CLIP
        {kSpecial | 0x3BFu, kNopU},                                           // WAITQ
        {kSpecial | reg(3, 3) | (31u << 6) | 0x32u, kAll | reg(0, 11) | (12u << 6) | 0x1Cu},
        {kNopL, kAll | reg(13, 12) | 0x17Du},                                       // FTOI4
        {kSpecial | kAll | reg(2, 13) | 0x37Du, kNopU},                             // SQI
        {(0x29u << 25) | reg(3, 0) | (static_cast<uint32_t>(-11) & 0x7FFu), kNopU}, // IBNE
        {kNopL, kNopU},
        {kNopL, kE | kNopU},
        {kNopL, kNopU},
    };
    std::vector<uint8_t> out;
    out.reserve(pairs.size() * 8);
    for (const auto &[lo, hi] : pairs) {
        push_u32(out, lo);
        push_u32(out, hi);
    }
    return out;
}

void write_image(const char *path, const std::vector<uint8_t> &img) {
    std::ofstream out(path, std::ios::binary);
    assert(out.is_open());
    out.write(reinterpret_cast<const char *>(img.data()), static_cast<std::streamsize>(img.size()));
}

} // namespace

int main(int argc, char **argv) {
    if (argc == 3) {
        write_image(argv[1], synthetic_image());
        write_image(argv[2], loop_image());
        return 0;
    }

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
    return 0;
}
