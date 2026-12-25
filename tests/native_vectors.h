// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "dfs_check.h"
#include "ps2_runtime.h"
#include <bit>
#include <cassert>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <vector>
#ifdef WITH_GENERATED_TABLE
#include <elf.h>
#include <fstream>
#else
#include "native_table.h"
#endif

struct Version {
    const char *name;
    uint32_t gp, cosine, sine, arcsine, arccosine;
    uint32_t stats, params, players, active, limit, camera, paused, bullets, head, tail;
};
constexpr Version versions[] = {
    {"us-2.0", 0x3b47f0, 0x2d71c8, 0x2d7398, 0x2d7c68, 0x2d7b68, 0x32e6a8, 0x32c4a8, 0x3ae764,
     0x3afd8c, 0x3ae5d0, 0x3af9d4, 0x3afc6c, 0x3b0138, 0x3b0140, 0x3b0148},
    {"us-1.1", 0x3a8f70, 0x2d3688, 0x2d3858, 0x2d4128, 0x2d4028, 0x323480, 0x321220, 0x3a2a34,
     0x3a4494, 0x3a27dc, 0x3a405c, 0x3a4374, 0x3a4830, 0x3a4838, 0x3a4840},
    {"eu", 0x3cd370, 0x2d7548, 0x2d7718, 0x2d7fe8, 0x2d7ee8, 0x32ea28, 0x32c828, 0x3c89b4, 0x3c9ff4,
     0x3c8820, 0x3c9c3c, 0x3c9ed4, 0x3ca340, 0x3ca348, 0x3ca350},
};

enum Return { None, Integer, Float };
struct NativeVectors {
    unsigned index;
    Version v;
    std::vector<uint8_t> ram;
    game_import_t imports = shim_imports();
    PS2Runtime runtime;
    static constexpr unsigned sp = 0x100000;
#ifdef WITH_GENERATED_TABLE
    std::vector<uint8_t> reference;
    bool compareScratchpad = false;
    std::vector<uint64_t> scratchpad() {
        std::vector<uint64_t> words;
        if (compareScratchpad)
            for (unsigned p = 0x70000000; p < 0x70004000; p += 8)
                words.push_back(imports.mmio_read(p, 8, nullptr));
        return words;
    }
#endif
    explicit NativeVectors(unsigned i)
        : index(i), v(versions[i]), ram(PS2_RAM_SIZE), runtime(imports) {
#ifdef WITH_GENERATED_TABLE
        // Load the verified setup ELF for guest libm and data.
        std::ifstream elf(TEST_ELF, std::ios::binary);
        Elf32_Ehdr header{};
        assert(elf.read(reinterpret_cast<char *>(&header), sizeof header));
        assert(header.e_phnum == 1 && header.e_phentsize == sizeof(Elf32_Phdr));
        Elf32_Phdr segment{};
        elf.seekg(header.e_phoff);
        assert(elf.read(reinterpret_cast<char *>(&segment), sizeof segment));
        assert(segment.p_type == PT_LOAD && segment.p_vaddr < ram.size() &&
               segment.p_filesz <= ram.size() - segment.p_vaddr);
        elf.seekg(segment.p_offset);
        assert(elf.read(reinterpret_cast<char *>(&ram[segment.p_vaddr]), segment.p_filesz));
#else
        // The synthetic table supplies only the guest math dependencies.
        g_ps2RecompiledFunctionTable[(v.cosine - 0x200000) / 4] = [](uint8_t *, R5900Context *c,
                                                                     PS2Runtime *) {
            c->f[0] = std::cos(c->f[12]);
            c->pc = getRegU32(c, 31);
        };
        g_ps2RecompiledFunctionTable[(v.sine - 0x200000) / 4] = [](uint8_t *, R5900Context *c,
                                                                   PS2Runtime *) {
            c->f[0] = std::sin(c->f[12]);
            c->pc = getRegU32(c, 31);
        };
        g_ps2RecompiledFunctionTable[(v.arcsine - 0x200000) / 4] = [](uint8_t *, R5900Context *c,
                                                                      PS2Runtime *) {
            c->f[0] = std::asin(c->f[12]);
            c->pc = getRegU32(c, 31);
        };
        g_ps2RecompiledFunctionTable[(v.arccosine - 0x200000) / 4] = [](uint8_t *, R5900Context *c,
                                                                        PS2Runtime *) {
            c->f[0] = std::acos(c->f[12]);
            c->pc = getRegU32(c, 31);
        };
#endif
    }
    unsigned calls = 0;
    void word(unsigned p, uint32_t x) {
        std::memcpy(&ram[p], &x, 4);
    }
    uint32_t word_at(unsigned p) {
        uint32_t x;
        std::memcpy(&x, &ram[p], 4);
        return x;
    }
    uint16_t half(unsigned p) const {
        uint16_t x;
        std::memcpy(&x, &ram[p], sizeof x);
        return x;
    }
    void put(unsigned p, std::initializer_list<float> values) {
        std::memcpy(&ram[p], values.begin(), values.size() * 4);
    }
    void expect(unsigned p, std::initializer_list<float> values) {
        assert(!std::memcmp(&ram[p], values.begin(), values.size() * 4));
    }
    int64_t run(const uint32_t *addresses, Return kind, std::initializer_list<uint32_t> args,
                std::initializer_list<float> floats = {}) {
        ++calls;
        uint32_t target = addresses[index];
        R5900Context start{};
        // Distinct sentinels expose clobbers and swaps of saved registers.
        for (int reg : {16, 17, 18, 19, 20, 21, 22, 23, 30})
            start.r[reg] = _mm_set_epi32(0, 0, 0x12340000 + reg, 0x56780000 + reg);
        for (int reg = 20; reg < 32; ++reg)
            start.f[reg] = -0.5f * reg;
        start.pc = target;
        start.r[28] = _mm_cvtsi32_si128(v.gp);
        start.r[29] = _mm_cvtsi32_si128(sp);
        start.r[31] = _mm_cvtsi32_si128(0x1234);
        unsigned i = 4;
        for (auto x : args)
            start.r[i++] = _mm_cvtsi64_si128(static_cast<int32_t>(x));
        i = 12;
        for (float x : floats)
            start.f[i++] = x;
        auto dispatch = [&](bool native, std::vector<uint8_t> &mem) {
            setenv("TS_NATIVE_PROMOTE", native ? "1" : "0", 1);
            assert(game_register_native_promotions(v.name));
            assert(bool(game_promote_lookup(target)) == native);
            auto ctx = start;
            runtime.rdram = mem.data();
            assert(runtime.dispatchGuestBranch(mem.data(), &ctx,
                                               {target | 0x80000000, 0, 0,
                                                PS2Runtime::GuestBranchKind::DirectCall,
                                                "native vectors"}));
            assert(ctx.pc == 0x1234);
            for (int reg : {16, 17, 18, 19, 20, 21, 22, 23, 28, 29, 30, 31})
                assert(!std::memcmp(&ctx.r[reg], &start.r[reg], 8));
            assert(!std::memcmp(ctx.f + 20, start.f + 20, 12 * sizeof(float)));
            if (kind == Integer)
                return static_cast<int64_t>(_mm_cvtsi128_si64(ctx.r[2]));
            if (kind == Float)
                return static_cast<int64_t>(std::bit_cast<uint32_t>(ctx.f[0]));
            return int64_t{};
        };
#ifdef WITH_GENERATED_TABLE
        reference = ram;
        auto initial = scratchpad();
        auto expected = dispatch(false, reference);
        auto generated = scratchpad();
        for (unsigned j = 0; j < initial.size(); ++j)
            imports.mmio_write(0x70000000 + 8 * j, 8, initial[j], nullptr);
#endif
        auto result = dispatch(true, ram);
#ifdef WITH_GENERATED_TABLE
        // Private stack frames below sp are scratch. Compare every caller-visible byte.
        auto native = scratchpad();
        for (unsigned j = 0; j < generated.size(); ++j)
            if (generated[j] != native[j]) {
                std::fprintf(stderr, "%s pc=%x scratchpad %x generated=%llx native=%llx\n", v.name,
                             target, 0x70000000 + 8 * j, (unsigned long long)generated[j],
                             (unsigned long long)native[j]);
                std::abort();
            }
        if (expected != result || std::memcmp(ram.data(), reference.data(), sp - 4096) ||
            std::memcmp(&ram[sp], &reference[sp], ram.size() - sp)) {
            std::fprintf(stderr, "%s vector %u pc=%x generated=%lld native=%lld\n", v.name, calls,
                         target, (long long)expected, (long long)result);
            for (unsigned j = 0; j < ram.size(); j++)
                if ((j < sp - 4096 || j >= sp) && ram[j] != reference[j]) {
                    std::fprintf(stderr, "RAM %x generated=%x native=%x\n", j, reference[j],
                                 ram[j]);
                    break;
                }
            std::abort();
        }
#endif
        return result;
    }
    static uint32_t bits(float x) {
        return std::bit_cast<uint32_t>(x);
    }
};

// Runs the vectors of each game version as one case, so the unit tests can take a version each. A
// suite with large_vectors also runs those for each version as a long case, in a harness test.
template <class Suite> int runVectors(int argc, char **argv) {
    CaseGroup cases(argc, argv);
    unsigned tested = 0;
    for (unsigned i = 0; i < std::size(versions); ++i) {
#ifdef WITH_GENERATED_TABLE
        if (std::string_view(versions[i].name) != TS_VERSION)
            continue;
#endif
        cases.run(versions[i].name, [&] { Suite(i).vectors(); });
        if constexpr (requires(Suite suite) { suite.large_vectors(); }) {
            cases.run_heavy(versions[i].name, [&] { Suite(i).large_vectors(); });
        }
        ++tested;
    }
    assert(tested);
    return 0;
}
