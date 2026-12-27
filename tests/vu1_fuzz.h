// SPDX-License-Identifier: GPL-3.0-or-later
// The random machines and programs of the VU1 parity tests and the digest of a finished run. No
// game byte is used.
#pragma once
#include "vu/vu1.h"
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <vector>

namespace vu1test {

inline constexpr uint64_t kDigestSeed = 1469598103934665603ull;
/** The digest of the finite value random programs. A change means a result changed by a bit. */
inline constexpr uint64_t kRandomDigest = 0xf058ba142a90c1fcull;

/** Step a xorshift stream. */
inline uint32_t next(uint32_t &seed) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

/** A float the VU1 treats specially, or random bits. Without non_finite no NaN or Inf is made. */
inline uint32_t special_word(uint32_t &seed, bool non_finite) {
    static constexpr std::array<uint32_t, 16> kSpecials = {
        0x7FC00000, 0xFFC00001, 0x7F800000, 0xFF800000, 0x00000001, 0x807FFFFF,
        0x7F7FFFFF, 0xFF7FFFFF, 0x00800000, 0x80800000, 0x00000000, 0x80000000,
        0x3F800000, 0xBF800000, 0x5F000000, 0x1F000000};
    next(seed);
    uint32_t word = (seed & 0x300u) ? kSpecials[seed & 15u] : seed;
    if (!non_finite && (word & 0x7F800000u) == 0x7F800000u)
        word ^= 0x40000000u;
    return word;
}

/** A random upper word over registers 0 to 7, so the pairs collide on registers. */
inline uint32_t random_upper(uint32_t &seed) {
    const uint32_t pick = next(seed);
    const uint32_t fields = next(seed);
    uint32_t word =
        ((fields & 15u) << 21) | (((fields >> 4) & 7u) << 16) | (((fields >> 7) & 7u) << 11);
    if (pick & 1u)
        word |= (((pick >> 1) % 12u) << 6) | 0x3Cu | ((pick >> 8) & 3u);
    else
        word |= (((fields >> 10) & 7u) << 6) | ((pick >> 1) % 0x30u);
    if ((fields >> 16) % 48u == 0)
        word |= 0x40000000u;
    return word;
}

/** A random lower word of any op but the transcendental unit ops, whose bits libm decides. */
inline uint32_t random_lower(uint32_t &seed) {
    static constexpr std::array<uint32_t, 29> kOpcodes = {
        0x00, 0x01, 0x04, 0x05, 0x08, 0x09, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18,
        0x1A, 0x1B, 0x1C, 0x20, 0x21, 0x24, 0x25, 0x28, 0x29, 0x2C, 0x2D, 0x2E, 0x2F, 0x00};
    static constexpr std::array<uint32_t, 33> kSpecials = {
        0x33C, 0x33D, 0x37C, 0x37D, 0x37E, 0x37F, 0x3BC, 0x3BD, 0x3BE, 0x3BF, 0x3FC,
        0x3FD, 0x3FE, 0x3FF, 0x43C, 0x43D, 0x43E, 0x43F, 0x67C, 0x6BC, 0x6BD, 0x6FC,
        0x73C, 0x73D, 0x73E, 0x73F, 0x77E, 0x7BC, 0x030, 0x031, 0x032, 0x034, 0x035};
    const uint32_t pick = next(seed);
    const uint32_t fields = next(seed);
    const uint32_t dest = fields & 15u, it = (fields >> 4) & 7u, is = (fields >> 7) & 7u;
    const uint32_t regs = (dest << 21) | (it << 16) | (is << 11);
    if (pick & 1u) {
        const uint32_t op = kSpecials[(pick >> 1) % kSpecials.size()];
        const uint32_t id = op < 0x40u ? ((fields >> 10) & (op == 0x32u ? 31u : 7u)) << 6 : 0u;
        return (0x40u << 25) | regs | id | op;
    }
    const uint32_t opcode = kOpcodes[(pick >> 1) % kOpcodes.size()];
    uint32_t imm = (fields >> 16) & 0x7FFu;
    if (opcode >= 0x20u)
        imm = static_cast<uint32_t>(static_cast<int32_t>((fields >> 16) % 17u) - 8) & 0x7FFu;
    if (opcode >= 0x10u && opcode <= 0x13u)
        return (opcode << 25) | ((fields >> 8) & 0xFFFFFFu);
    return (opcode << 25) | regs | imm;
}

/** A machine of special values whose micro memory repeats a random program of 256 pairs. */
inline VU1 fuzz_machine(uint32_t index, bool non_finite) {
    VU1 v;
    vu1_reset(&v);
    uint32_t seed = index * 2654435761u + 7u;
    v.top = 64;
    v.itop = 32;
    v.status = (index & 1u) ? 0xC0u : 0u;
    v.clip = next(seed) & 0xFFFFFFu;
    v.mac = next(seed) & 0xFFFFu;
    v.r = 0x3F800000u | (next(seed) & 0x7FFFFFu);
    for (unsigned reg = 1; reg < 32; ++reg)
        for (unsigned lane = 0; lane < 4; ++lane)
            v.vf[reg][lane] = special_word(seed, non_finite);
    for (unsigned lane = 0; lane < 4; ++lane)
        v.acc[lane] = special_word(seed, non_finite);
    v.q = std::bit_cast<float>(special_word(seed, non_finite));
    v.p = std::bit_cast<float>(special_word(seed, non_finite));
    v.i_reg = std::bit_cast<float>(special_word(seed, non_finite));
    for (unsigned reg = 1; reg < 16; ++reg)
        v.vi[reg] = static_cast<uint16_t>(next(seed));
    for (unsigned i = 0; i < sizeof v.data; i += 4) {
        const uint32_t word = special_word(seed, non_finite);
        std::memcpy(v.data + i, &word, sizeof word);
    }
    for (unsigned i = 0; i < 256; ++i) {
        const uint32_t upper = random_upper(seed);
        uint32_t words[2] = {random_lower(seed), upper};
        if (next(seed) % 32u == 0) {
            words[0] = special_word(seed, non_finite);
            words[1] |= 0x80000000u;
        }
        for (unsigned copy = 0; copy < 2048; copy += 256)
            std::memcpy(v.micro + static_cast<size_t>(copy + i) * 8, words, sizeof words);
    }
    return v;
}

/** Fold bytes into an FNV 1a digest, a word at a time. */
inline uint64_t hash_bytes(uint64_t h, const void *bytes, size_t size) {
    const auto *p = static_cast<const uint8_t *>(bytes);
    for (size_t i = 0; i < size; i += sizeof(uint64_t)) {
        uint64_t word = 0;
        std::memcpy(&word, p + i, size - i < sizeof word ? size - i : sizeof word);
        h = (h ^ word) * 1099511628211ull;
        h ^= h >> 29;
    }
    return h;
}

/** Fold every field of a finished machine and the packets it sent into the digest. */
inline uint64_t hash_run(uint64_t h, const VU1 &v,
                         const std::vector<std::vector<uint8_t>> &packets) {
    h = hash_bytes(h, v.vf, sizeof v.vf);
    h = hash_bytes(h, v.vi, sizeof v.vi);
    h = hash_bytes(h, v.acc, sizeof v.acc);
    const uint32_t scalars[] = {std::bit_cast<uint32_t>(v.q),
                                std::bit_cast<uint32_t>(v.p),
                                std::bit_cast<uint32_t>(v.i_reg),
                                v.r,
                                v.status,
                                v.mac,
                                v.clip,
                                v.tpc,
                                v.hit_limit ? 1u : 0u};
    h = hash_bytes(h, scalars, sizeof scalars);
    h = hash_bytes(h, v.data, sizeof v.data);
    const uint64_t counts[] = {v.instructions, v.kicks, packets.size()};
    h = hash_bytes(h, counts, sizeof counts);
    for (const auto &packet : packets)
        h = hash_bytes(h, packet.data(), packet.size());
    return h;
}

} // namespace vu1test
