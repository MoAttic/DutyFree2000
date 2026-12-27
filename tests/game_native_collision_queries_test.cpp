// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "fakes/fake_diagnostics.h"
#include "ps2_runtime.h"
#include <bit>
#include <cassert>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <vector>
#include "native_table.h"

struct Version {
    const char *name;
    uint32_t gp, cosine, sine;
};
constexpr Version versions[] = {{"us-2.0", 0x3b47f0, 0x2d71c8, 0x2d7398},
                                {"us-1.1", 0x3a8f70, 0x2d3688, 0x2d3858},
                                {"eu", 0x3cd370, 0x2d7548, 0x2d7718}};
constexpr uint32_t bcd2int[] = {0x002B3988, 0x002B0018, 0x002B3CF0};
constexpr uint32_t int2bcd[] = {0x002B39A0, 0x002B0030, 0x002B3D08};
constexpr uint32_t clock2u32[] = {0x002B39C8, 0x002B0058, 0x002B3D30};
constexpr uint32_t u322clock[] = {0x002B3A88, 0x002B0118, 0x002B3DF0};
constexpr uint32_t bubbleSort[] = {0x002B48F8, 0x002B0F70, 0x002B4C60};

enum Return { None, Integer, Float };
static void vectors(unsigned index) {
    auto v = versions[index];
    std::vector<uint8_t> ram(PS2_RAM_SIZE);
    PS2Runtime runtime(shim_imports());
    constexpr unsigned sp = 0x100000;
    // The synthetic table supplies only the two guest math dependencies.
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
    unsigned calls = 0;
    constexpr unsigned a = 0x100, b = 0x200;
    auto run = [&](const uint32_t *addresses, Return kind, std::initializer_list<uint32_t> args,
                   std::initializer_list<float> floats = {}) {
        ++calls;
        uint32_t target = addresses[index];
        R5900Context start;
        start.pc = target;
        start.r[28] = _mm_cvtsi32_si128(v.gp);
        start.r[29] = _mm_cvtsi32_si128(sp);
        start.r[31] = _mm_cvtsi32_si128(0x1234);
        unsigned i = 4;
        for (auto x : args)
            start.r[i++] = _mm_cvtsi64_si128(static_cast<int32_t>(x));
        i = 0;
        for (float x : floats) {
            if (i < 8)
                start.f[12 + i] = x;
            else
                std::memcpy(&ram[sp + 8 * (i - 8)], &x, 4);
            ++i;
        }
        auto dispatch = [&](bool native, std::vector<uint8_t> &mem) {
            dfs::sys::fake_diagnostics().native_promote = native;
            assert(game_register_native_promotions(v.name));
            assert(bool(game_promote_lookup(target)) == native);
            auto ctx = start;
            runtime.rdram = mem.data();
            assert(runtime.dispatchGuestBranch(mem.data(), &ctx,
                                               {target | 0x80000000, 0, 0,
                                                PS2Runtime::GuestBranchKind::DirectCall,
                                                "collision_queries"}));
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
        auto result = dispatch(true, ram);
        return result;
    };
    assert(run(bcd2int, Integer, {0x59}) == 59);
    assert(run(int2bcd, Integer, {93}) == 0x93);
    ram[a] = 23;
    ram[a + 4] = 42;
    for (uint32_t t : {0u, 123456789u, 3000000000u}) {
        run(u322clock, None, {a, t});
        assert(ram[a] == 23 && ram[a + 4] == 42);
        assert(run(clock2u32, Integer, {a}) == static_cast<int32_t>(t));
    }
    int items[] = {-1, 0, 7, 1, 7, 2, 3, 3};
    std::memcpy(&ram[a], items, sizeof items);
    run(bubbleSort, None, {a, b, 4});
    unsigned sorted[] = {a + 8, a + 16, a + 24, a};
    assert(!std::memcmp(&ram[b], sorted, sizeof sorted));
    std::printf("%s collision_queries vectors=%u\n", v.name, calls);
}
static int test_main(int argc, char **argv) {
    CaseGroup cases(argc, argv);
    unsigned tested = 0;
    for (unsigned i = 0; i < std::size(versions); ++i) {
        cases.run(versions[i].name, [&] { vectors(i); });
        ++tested;
    }
    assert(tested);
    return 0;
}

int main(int argc, char **argv) {
    test_begin();
    const int status = test_main(argc, argv);
    return test_finish() != 0 ? 1 : status;
}
