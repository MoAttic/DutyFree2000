// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_vu1.h"
#include "dfs_check.h"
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

/**
 * A vertex loop of the shape a game runs: matrix loads, then for each of 32 vertices a skin by one
 * bone, a transform, a perspective divide, a clip test, a light, the conversions and the stores,
 * and one XGKICK. Data memory holds the bones at 0, the matrix and lights at 16, the vertices at 64
 * (position, normal, texture coordinate, bone) and the output at 512.
 */
std::vector<uint8_t> loop_image() {
    constexpr uint32_t kX = 8u, kXy = 12u, kXyz = 14u, kAll = 15u;
    constexpr uint32_t kMulAx = 0x1BCu, kMaddAy = 0x0BDu, kMaddAz = 0x0BEu;
    constexpr uint32_t kMadd = 0x08u, kMax = 0x10u, kMul = 0x18u, kMulQ = 0x1Cu, kMiniI = 0x1Fu;
    constexpr uint32_t kAdd = 0x28u, kClip = 0x1FFu, kFtoi0 = 0x17Cu, kFtoi4 = 0x17Du;
    constexpr uint32_t kLqi = 0x37Cu, kSqi = 0x37Du, kDiv = 0x3BCu, kWaitQ = 0x3BFu;
    constexpr uint32_t kMtir = 0x3FCu, kXgkick = 0x6FCu, kIadd = 0x30u;
    const auto up = [](uint32_t op, uint32_t dest, uint32_t ft, uint32_t fs, uint32_t fd = 0) {
        return (dest << 21) | (ft << 16) | (fs << 11) | (fd << 6) | op;
    };
    const auto special = [](uint32_t op, uint32_t dest, uint32_t ft, uint32_t fs) {
        return (0x40u << 25) | (dest << 21) | (ft << 16) | (fs << 11) | op;
    };
    const auto low = [](uint32_t op, uint32_t dest, uint32_t it, uint32_t is, int32_t imm) {
        return (op << 25) | (dest << 21) | (it << 16) | (is << 11) |
               (static_cast<uint32_t>(imm) & 0x7FFu);
    };
    const auto iaddiu = [&low](uint32_t it, int32_t imm) { return low(0x08u, 0, it, 0, imm); };
    std::vector<std::pair<uint32_t, uint32_t>> pairs = {
        {iaddiu(7, 64), kNopU},
        {iaddiu(2, 512), kNopU},
        {iaddiu(3, 32), kNopU},
    };
    for (uint32_t reg = 1; reg <= 9; ++reg)
        pairs.emplace_back(low(0x00u, kAll, reg, 0, static_cast<int32_t>(15 + reg)), kNopU);
    pairs.emplace_back(low(0x00u, kAll, 23, 0, 25), kNopU);
    pairs.emplace_back(0x437F0000u, 0x80000000u | kNopU); // LOI 255
    const auto loop = static_cast<int32_t>(pairs.size());
    const std::vector<std::pair<uint32_t, uint32_t>> body = {
        {special(kLqi, kAll, 10, 7), kNopU},
        {special(kLqi, kAll, 11, 7), kNopU},
        {special(kLqi, kAll, 12, 7), kNopU},
        {special(kLqi, kAll, 13, 7), kNopU},
        {special(kMtir, 0, 6, 13), kNopU},
        {low(0x00u, kAll, 14, 6, 0), kNopU},
        {low(0x00u, kAll, 15, 6, 1), kNopU},
        {low(0x00u, kAll, 16, 6, 2), kNopU},
        {low(0x00u, kAll, 17, 6, 3), kNopU},
        {kNopL, up(kMulAx, kAll, 10, 14)},
        {kNopL, up(kMaddAy, kAll, 10, 15)},
        {kNopL, up(kMaddAz, kAll, 10, 16)},
        {kNopL, up(kMadd + 3, kAll, 0, 17, 18)},
        {kNopL, up(kMulAx, kAll, 18, 1)},
        {kNopL, up(kMaddAy, kAll, 18, 2)},
        {kNopL, up(kMaddAz, kAll, 18, 3)},
        {kNopL, up(kMadd + 3, kAll, 18, 4, 19)},
        {special(kDiv, (3u << 2) | 3u, 19, 0), up(kMulAx, kAll, 11, 14)},
        {kNopL, up(kMaddAy, kAll, 11, 15)},
        {kNopL, up(kMadd + 2, kAll, 11, 16, 20)},
        {kNopL, up(kClip, kXyz, 19, 19)},
        {kNopL, up(kMulAx, kAll, 20, 5)},
        {kNopL, up(kMaddAy, kAll, 20, 6)},
        {(0x12u << 25) | 0x3FFFFu, up(kMadd + 2, kAll, 20, 7, 21)},       // FCAND
        {special(kIadd, 0, 0, 1) | (4u << 6), up(kMax, kAll, 0, 21, 21)}, // IADD vi4
        {low(0x05u, kX, 4, 2, 128), up(kMul, kAll, 21, 9, 22)},           // ISW
        {special(kWaitQ, 0, 0, 0), up(kAdd, kAll, 8, 22, 22)},
        {low(0x1Au, 0, 5, 6, 0), up(kMiniI, kAll, 0, 22, 22)}, // FMAND
        {kNopL, up(kMulQ, kXyz, 0, 19, 19)},
        {kNopL, up(kMulQ, kAll, 0, 12, 12)},
        {kNopL, up(kAdd, kXy, 23, 19, 19)},
        {kNopL, up(kFtoi4, kAll, 19, 19)},
        {special(kSqi, kAll, 2, 12), up(kFtoi0, kAll, 22, 22)},
        {special(kSqi, kAll, 2, 22), kNopU},
        {special(kSqi, kAll, 2, 19), kNopU},
        {low(0x09u, 0, 3, 3, 1), kNopU},
    };
    pairs.insert(pairs.end(), body.begin(), body.end());
    const auto branch = static_cast<int32_t>(pairs.size());
    pairs.emplace_back(low(0x29u, 0, 3, 0, loop - branch - 1), kNopU); // IBNE
    pairs.emplace_back(kNopL, kNopU);
    pairs.emplace_back(iaddiu(8, 511), kNopU);
    pairs.emplace_back(special(kXgkick, 0, 0, 8), kNopU);
    pairs.emplace_back(kNopL, kE | kNopU);
    pairs.emplace_back(kNopL, kNopU);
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
