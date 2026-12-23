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
#ifdef WITH_GENERATED_TABLE
#include <elf.h>
#include <fstream>
#else
#include "native_table.h"
#endif

struct Version {
    const char *name;
    uint32_t gp, cosine, sine;
};
constexpr Version versions[] = {{"us-2.0", 0x3b47f0, 0x2d71c8, 0x2d7398},
                                {"us-1.1", 0x3a8f70, 0x2d3688, 0x2d3858},
                                {"eu", 0x3cd370, 0x2d7548, 0x2d7718}};
constexpr uint32_t hittestMoveCircleToPoint[] = {0x00208F70, 0x00208D18, 0x00208F70};
constexpr uint32_t hittestMoveCircleToLine[] = {0x00209150, 0x00208EF8, 0x00209150};
constexpr uint32_t hittestMoveCircleToCircle[] = {0x002094A0, 0x00209248, 0x002094A0};
constexpr uint32_t hittestLineBox[] = {0x00209640, 0x002093E8, 0x00209640};
constexpr uint32_t hittestLineTri[] = {0x00209818, 0x002095C0, 0x00209818};
constexpr uint32_t hittestLinePoly[] = {0x00209B08, 0x002098B0, 0x00209B08};
constexpr uint32_t hittestLineCyl[] = {0x00209DC8, 0x00209B70, 0x00209DC8};
constexpr uint32_t HitTestLineCylinder[] = {0x0020A080, 0x00209E28, 0x0020A080};
constexpr uint32_t HitTestDistanceLineSegmentToLineSegmentSquared[] = {0x0020B1A8, 0x0020AF50,
                                                                       0x0020B1A8};
constexpr uint32_t matrixLook[] = {0x002B4F78, 0x002B15F0, 0x002B52E0};
constexpr uint32_t matrixLookAt[] = {0x002B5208, 0x002B1880, 0x002B5570};
constexpr uint32_t rotx2fquat[] = {0x002B3D80, 0x002B03F8, 0x002B40E8};
constexpr uint32_t roty2fquat[] = {0x002B3DD8, 0x002B0450, 0x002B4140};
constexpr uint32_t rotz2fquat[] = {0x002B3E30, 0x002B04A8, 0x002B4198};
constexpr uint32_t bcd2int[] = {0x002B3988, 0x002B0018, 0x002B3CF0};
constexpr uint32_t int2bcd[] = {0x002B39A0, 0x002B0030, 0x002B3D08};
constexpr uint32_t clock2u32[] = {0x002B39C8, 0x002B0058, 0x002B3D30};
constexpr uint32_t u322clock[] = {0x002B3A88, 0x002B0118, 0x002B3DF0};
constexpr uint32_t bubbleSort[] = {0x002B48F8, 0x002B0F70, 0x002B4C60};
constexpr uint32_t v3Normalize[] = {0x0025A5B8, 0x00257D40, 0x0025A8E8};
constexpr uint32_t v3NormalizeFaster[] = {0x0025A668, 0x00257DF0, 0x0025A998};

enum Return { None, Integer, Float };
static void vectors(unsigned index) {
    auto v = versions[index];
    std::vector<uint8_t> ram(PS2_RAM_SIZE);
    PS2Runtime runtime(shim_imports());
    constexpr unsigned sp = 0x100000;
#ifdef WITH_GENERATED_TABLE
    // Load the verified setup ELF for guest libm and collision constants.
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
    auto reference = ram;
#else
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
#endif
    unsigned calls = 0;
    constexpr unsigned a = 0x100, b = 0x200, c = 0x300, d = 0x400, e = 0x500, hit = 0x600,
                       norm = 0x700, idx = 0x800;
    auto put = [&](unsigned p, std::initializer_list<float> values) {
        std::memcpy(&ram[p], values.begin(), values.size() * 4);
    };
    auto expect = [&](unsigned p, std::initializer_list<float> values) {
        assert(!std::memcmp(&ram[p], values.begin(), values.size() * 4));
    };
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
#ifdef WITH_GENERATED_TABLE
        std::memcpy(reference.data(), ram.data(), 0x900);
        std::memcpy(&reference[sp], &ram[sp], 24);
        auto expected = dispatch(false, reference);
#endif
        auto result = dispatch(true, ram);
#ifdef WITH_GENERATED_TABLE
        // Private stack frames below sp are scratch. Compare every caller-visible byte.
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
    };
    auto bits = [](float x) { return std::bit_cast<uint32_t>(x); };
    assert(run(hittestMoveCircleToPoint, Float, {norm}, {0, 0, 1, 1, 0, 3, 0}) == bits(2));
    run(hittestMoveCircleToPoint, Float, {norm}, {1, 1, 2, 0.6f, 0.8f, 4, 4});
    assert(run(hittestMoveCircleToPoint, Float, {0}, {0, 0, 1, 1, 0, 0, 2}) == bits(FLT_MAX));
    run(hittestMoveCircleToPoint, Float, {norm}, {0, 0, 0, 1, 0, 1, 0});
    assert(run(hittestMoveCircleToLine, Float, {norm}, {0, 0, 1, 0, 4, -2, 3, 2, 3}) == bits(0.5f));
    run(hittestMoveCircleToLine, Float, {0}, {0, 0, 1, 0, 0, 1, 2, 3, 4});
    run(hittestMoveCircleToLine, Float, {norm}, {0, 0, 1, 0, 4, 0, 3, 0, 3});
    assert(run(hittestMoveCircleToCircle, Float, {norm}, {0, 0, 1, 2, 0, 2.5f, 0, 1}) ==
           bits(0.25f));
    put(a, {-2, 0, 0});
    put(b, {1, 0, 0});
    put(c, {-1, -1, -1});
    put(d, {1, 1, 1});
    assert(run(hittestLineBox, Integer, {a, b, c, d}) == 1);
    put(b, {-1, 0, 0});
    assert(!run(hittestLineBox, Integer, {a, b, c, d}));
    put(a, {0.5f, 0.5f, 1});
    put(b, {0, 0, -1});
    put(c, {0, 0, 0, 2, 0, 0, 0, 2, 0});
    put(d, {0, 0, 1});
    assert(run(hittestLineTri, Integer, {a, b, c, c + 12, c + 24, hit, norm}) == 1);
    expect(hit, {0.5f, 0.5f, 0});
    expect(norm, {0, 0, 4});
    ram[idx] = 0;
    ram[idx + 1] = 1;
    ram[idx + 2] = 2;
    assert(run(hittestLinePoly, Integer, {a, b, c, idx, 3, d, hit, norm}) == 1);
    expect(norm, {0, 0, 1});
    put(a, {3, 3, 1});
    assert(!run(hittestLinePoly, Integer, {a, b, c, idx, 3, d, 0, 0}));
    assert(!run(hittestLineTri, Integer, {a, b, c, c + 12, c + 24, 0, 0}));
    assert(run(hittestLineCyl, Integer, {hit, norm}, {0, 0, 0, 1, 3, 1, 0, 0, -3, 1, 0}) == 1);
    expect(hit, {-1, 1, 0});
    assert(!run(hittestLineCyl, Integer, {hit, norm}, {0, 0, 0, 1, 3, 1, 0, 0, -3, 1, 2}));
    put(a, {-3, 1, 0});
    put(b, {1, 0, 0});
    put(c, {0, 0, 0});
    put(d, {0, 3, 0});
    assert(run(HitTestLineCylinder, Integer, {a, b, c, d, hit, norm}, {1}) == 1);
    expect(hit, {-1, 1, 0});
    put(a, {0, 4, 0});
    put(b, {0, -1, 0});
    assert(run(HitTestLineCylinder, Integer, {a, b, c, d, hit, norm}, {1}) == 1);
    expect(hit, {0, 3, 0});
    put(a, {2, 4, 0});
    assert(!run(HitTestLineCylinder, Integer, {a, b, c, d, 0, 0}, {1}));
    put(a, {-1, 0, 0});
    put(b, {1, 0, 0});
    put(c, {0, -1, 2});
    put(d, {0, 1, 2});
    assert(run(HitTestDistanceLineSegmentToLineSegmentSquared, Float, {a, b, c, d, hit, norm}) ==
           bits(4));
    for (int x = -3; x <= 3; x += 3)
        for (int y = -3; y <= 3; y += 3) {
            put(c, {float(x), float(y) - 1, 1});
            put(d, {float(x), float(y) + 1, 1});
            run(HitTestDistanceLineSegmentToLineSegmentSquared, Float, {a, b, c, d, hit, norm});
        }
    put(c, {-1, 1, 0});
    put(d, {1, 1, 0});
    assert(run(HitTestDistanceLineSegmentToLineSegmentSquared, Float, {a, b, c, d, 0, 0}) ==
           bits(1));
    put(a, {1, 2, 3});
    put(b, {3, 3, -1});
    put(c, {0, 1, 0.5f});
    run(matrixLook, None, {d}, {1, 2, 3, 2, 1, -4, 0, 1, 0.5f});
    run(matrixLookAt, None, {e, a, b, c});
    assert(!std::memcmp(&ram[d], &ram[e], 64));
    run(matrixLook, None, {e}, {1, 2, 3, 0, 0, 0, 0, 1, 0});
    unsigned axis = 1;
    for (auto fn : {rotx2fquat, roty2fquat, rotz2fquat}) {
        run(fn, None, {a}, {0});
        expect(a, {1, 0, 0, 0});
        for (float angle : {-0.75f, 2.5f, 17.25f}) {
            run(fn, None, {a}, {angle});
            float q[4];
            std::memcpy(q, &ram[a], sizeof q);
            assert(q[axis] != 0 && std::abs(q[0] * q[0] + q[axis] * q[axis] - 1) < 1e-5f);
        }
        ++axis;
    }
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
    put(a, {3, 4, 0});
    run(v3Normalize, None, {b, a});
    expect(b, {0.6f, 0.8f, 0});
    run(v3NormalizeFaster, None, {a, a});
    expect(a, {0.6f, 0.8f, 0});
    put(a, {1, -2, 3});
    run(v3Normalize, None, {b, a});
    run(v3NormalizeFaster, None, {a, a});
    put(a, {0, -0.0f, 0});
    run(v3Normalize, None, {b, a});
    uint32_t saturated[] = {0x7fffffff, 0xffffffff, 0x7fffffff};
    assert(!std::memcmp(&ram[b], saturated, sizeof saturated));
    run(v3NormalizeFaster, None, {a, a});
    expect(a, {0, -0.0f, 0});
    std::printf("%s collision_queries vectors=%u\n", v.name, calls);
}
static int test_main(int argc, char **argv) {
    CaseGroup cases(argc, argv);
    unsigned tested = 0;
    for (unsigned i = 0; i < std::size(versions); ++i) {
#ifdef WITH_GENERATED_TABLE
        if (std::string_view(versions[i].name) != TS_VERSION)
            continue;
#endif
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
