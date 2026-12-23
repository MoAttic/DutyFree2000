// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "fakes/fake_diagnostics.h"
#include "ps2_runtime.h"
#include <bit>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <vector>

#ifndef WITH_GENERATED_TABLE
#include "native_table.h"
#endif

// Independent addresses from the three Decomp maps and the next-axis
// table referenced by both matrix conversions in each ELF.
struct Version {
    const char *name;
    uint32_t gp, nextAxis;
};
constexpr Version versions[] = {
    {"us-2.0", 0x3b47f0, 0x3a9a80},
    {"us-1.1", 0x3a8f70, 0x39e4a0},
    {"eu", 0x3cd370, 0x3c25d0},
};
constexpr uint32_t matrixTrans[] = {0x002B4E40, 0x002B14B8, 0x002B51A8};
constexpr uint32_t matrixScale[] = {0x002B4EA8, 0x002B1520, 0x002B5210};
constexpr uint32_t matrixScaleSet[] = {0x002B4F20, 0x002B1598, 0x002B5288};
constexpr uint32_t matrixVecMulAligned[] = {0x002B54C8, 0x002B1B40, 0x002B5830};
constexpr uint32_t matrixVec3Mul4Aligned[] = {0x002B5570, 0x002B1BE8, 0x002B58D8};
constexpr uint32_t matrixVecRotAligned[] = {0x002B5638, 0x002B1CB0, 0x002B59A0};
constexpr uint32_t matrixToQuaternion[] = {0x002B56D8, 0x002B1D50, 0x002B5A40};
constexpr uint32_t matrixToQuaternionNew[] = {0x002B5970, 0x002B1FE8, 0x002B5CD8};
constexpr uint32_t calInbetweenMatrix[] = {0x002B5C08, 0x002B2280, 0x002B5F70};
constexpr uint32_t hittestBoxBox[] = {0x002095B8, 0x00209360, 0x002095B8};
constexpr uint32_t HitTestLineSphere[] = {0x0020A8D8, 0x0020A680, 0x0020A8D8};
constexpr uint32_t HitTestLineBox[] = {0x0020AA80, 0x0020A828, 0x0020AA80};
constexpr uint32_t HitTestDistancePointToLineSquared[] = {0x0020ACF0, 0x0020AA98, 0x0020ACF0};
constexpr uint32_t HitTestDistancePointToLineSegmentSquared[] = {0x0020ADD0, 0x0020AB78,
                                                                 0x0020ADD0};
constexpr uint32_t HitTestDistanceLineSegmentToPlane[] = {0x0020AF20, 0x0020ACC8, 0x0020AF20};

static std::vector<uint8_t> vectors(unsigned index, bool native) {
    auto version = versions[index];
    std::vector<uint8_t> ram(PS2_RAM_SIZE);
    PS2Runtime runtime(shim_imports());
    runtime.rdram = ram.data();
    constexpr int next[] = {1, 2, 0};
    std::memcpy(&ram[version.nextAxis], next, sizeof next);
    R5900Context ctx;
    unsigned calls = 0;
    std::vector<uint8_t> writes;
    constexpr unsigned a = 0x100, b = 0x200, c = 0x300, d = 0x400, hit = 0x500, norm = 0x600;
    auto run = [&](const uint32_t *addresses, std::initializer_list<uint32_t> pointers,
                   std::initializer_list<float> floats = {}) {
        uint32_t target = addresses[index];
        assert(bool(game_promote_lookup(target)) == native);
        ctx = R5900Context{};
        ctx.pc = target;
        ctx.r[28] = _mm_cvtsi32_si128(version.gp);
        ctx.r[29] = _mm_cvtsi32_si128(0x100000);
        ctx.r[31] = _mm_cvtsi32_si128(0x1234);
        int reg = 4;
        for (auto p : pointers)
            ctx.r[reg++] = _mm_cvtsi64_si128(static_cast<int32_t>(p));
        reg = 12;
        for (float f : floats)
            ctx.f[reg++] = f;
        assert(runtime.dispatchGuestBranch(ram.data(), &ctx,
                                           {target | 0x80000000, 0, 0,
                                            PS2Runtime::GuestBranchKind::DirectCall,
                                            "matrix_transforms"}));
        assert(ctx.pc == 0x1234 && getRegU32(&ctx, 29) == 0x100000);
        // Compare the entire argument area after every call, including
        // untouched inputs and padding. Guest stack scratch is private.
        writes.insert(writes.end(), ram.begin(), ram.begin() + norm + 0x100);
        ++calls;
        return _mm_cvtsi128_si64(ctx.r[2]);
    };
    auto put = [&](unsigned addr, std::initializer_list<float> values) {
        std::memcpy(&ram[addr], values.begin(), values.size() * sizeof(float));
    };
    auto expect = [&](unsigned addr, std::initializer_list<float> values) {
        if (std::memcmp(&ram[addr], values.begin(), values.size() * sizeof(float))) {
            std::fprintf(stderr, "%s native=%d vector=%u address=%x\n", version.name, native, calls,
                         addr);
            std::abort();
        }
    };
    auto distance = [&](float value) {
        assert(std::bit_cast<uint32_t>(ctx.f[0]) == std::bit_cast<uint32_t>(value));
    };

    run(matrixScale, {a}, {-2});
    expect(a, {-2, 0, 0, 0, 0, -2, 0, 0, 0, 0, -2, 0, 0, 0, 0, 1});
    run(matrixScaleSet, {a}, {2, 0, -4});
    expect(a, {2, 0, 0, 0, 0, 0, 0, 0, 0, 0, -4, 0, 0, 0, 0, 1});
    run(matrixTrans, {a | 0x80000000}, {1, 2, 3});
    expect(a, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 2, 3, 1});
    run(calInbetweenMatrix, {b, a, c}, {0});
    expect(c, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 2, 3, 1});
    put(a, {1, 2, 3, 4, 2, 3, 4, 5, 3, 4, 5, 6, 4, 5, 6, 7});
    put(b, {1, 2, 3, -7});
    run(matrixVecMulAligned, {a, b});
    expect(b, {18, 25, 32, -7});
    put(b, {1, 2, 3, -7});
    run(matrixVecRotAligned, {a, b});
    expect(b, {14, 20, 26, -7});
    put(b, {1, 2, 3, -7});
    run(matrixVec3Mul4Aligned, {a, b, b});
    expect(b, {18, 25, 32, 39});
    put(b, {0.5f, -1, 2, 8});
    run(matrixVec3Mul4Aligned, {a, b, c});
    expect(b, {0.5f, -1, 2, 8});
    expect(c, {8.5f, 11, 13.5f, 16});
    for (auto convert : {matrixToQuaternion, matrixToQuaternionNew}) {
        put(a, {1, 2, 0, 0, -2, 1, 0, 0, 0, 0, 1, 0});
        run(convert, {b, a});
        expect(b, {0, 0, 1, 1});
        for (unsigned axis = 0; axis < 3; ++axis) {
            put(a, {-1, 0, 0, 0, 0, -1, 0, 0, 0, 0, -1, 0});
            put(a + 20 * axis, {1});
            run(convert, {b, a});
            expect(b, {float(axis == 0), float(axis == 1), float(axis == 2), 0});
        }
    }

    put(a, {-1, -1, -1});
    put(b, {1, 1, 1});
    put(c, {1, 1, 1});
    put(d, {3, 3, 3});
    assert(run(hittestBoxBox, {a, b, c, d}) == 1);
    put(c, {1, 1, 2});
    assert(run(hittestBoxBox, {a, b, c, d}) == 0);
    put(c, {-3, 0, 0});
    put(d, {1, 0, 0});
    put(hit, {8, 8, 8, 9});
    put(norm, {8, 8, 8, 9});
    assert(run(HitTestLineBox, {c, d, a, b, hit, norm}) == 1);
    expect(hit, {-1, 0, 0, 9});
    expect(norm, {-1, 0, 0, 9});
    put(c, {0, 0, 0});
    assert(run(HitTestLineBox, {c, d, a, b, hit, norm}) == 1);
    expect(hit, {0, 0, 0, 9});
    expect(norm, {-1, 0, 0, 9});
    put(c, {-3, 2, 0});
    assert(run(HitTestLineBox, {c, d, a, b, hit, 0}) == 0);
    expect(hit, {-1, 2, 0, 9});
    put(d, {0, 0, 0});
    assert(run(HitTestLineBox, {c, d, a, b, 0, 0}) == 0);
    put(c, {0, 0, 3});
    put(d, {0, 0, -2});
    assert(run(HitTestLineBox, {c, d, a, b, 0, norm}) == 1);
    expect(norm, {0, 0, 1, 9});

    put(a, {-3, 0, 0});
    put(b, {1, 0, 0});
    put(c, {0, 0, 0});
    assert(run(HitTestLineSphere, {a, b, c, hit, norm}, {4}) == 1);
    expect(hit, {-2, 0, 0, 9});
    expect(norm, {-2, 0, 0, 9});
    put(a, {-3, 2, 0});
    assert(run(HitTestLineSphere, {a, b, c, 0, norm}, {4}) == 1);
    expect(norm, {0, 2, 0, 9});
    assert(run(HitTestLineSphere, {a, b, c, 0, 0}, {4}) == 1);
    assert(run(HitTestLineSphere, {a, b, c, hit, norm}, {1}) == 0);
    expect(hit, {-2, 0, 0, 9});

    run(HitTestDistancePointToLineSquared, {a, c, b, hit});
    distance(4);
    expect(hit, {-3, 0, 0, 9});
    run(HitTestDistancePointToLineSquared, {a, c, b, 0});
    distance(4);
    run(HitTestDistancePointToLineSegmentSquared, {a, c, b, hit});
    distance(13);
    expect(hit, {0, 0, 0, 9});
    run(HitTestDistancePointToLineSegmentSquared, {a, c, c, 0});
    distance(13);
    put(a, {3, 4, 0});
    run(HitTestDistancePointToLineSegmentSquared, {a, c, b, hit});
    distance(20);
    expect(hit, {1, 0, 0, 9});
    put(b, {6, 0, 0});
    run(HitTestDistancePointToLineSegmentSquared, {a, c, b, hit});
    distance(16);
    expect(hit, {3, 0, 0, 9});

    put(d, {0, 1, 0});
    put(b, {1, -4, 0});
    run(HitTestDistanceLineSegmentToPlane, {a, b, c, d, hit, norm});
    distance(0);
    expect(hit, {2, 0, 0, 9});
    expect(norm, {2, 0, 0, 9});
    run(HitTestDistanceLineSegmentToPlane, {a, b, c, d, 0, 0});
    distance(0);
    put(a, {3, -2, 0});
    run(HitTestDistanceLineSegmentToPlane, {a, b, c, d, hit, norm});
    distance(-2);
    expect(hit, {3, -2, 0, 9});
    expect(norm, {3, 0, 0, 9});
    put(a, {3, 2, 0});
    put(b, {1, 2, 0});
    run(HitTestDistanceLineSegmentToPlane, {a, b, c, d, hit, norm});
    distance(2);
    expect(hit, {1, 2, 0, 9});
    expect(norm, {1, 0, 0, 9});
    std::printf("%s matrix_transforms native=%d vectors=%u\n", version.name, native, calls);
    return writes;
}

static int test_main(int argc, char **argv) {
    CaseGroup cases(argc, argv);
    unsigned tested = 0;
    for (unsigned i = 0; i < std::size(versions); ++i) {
        auto name = versions[i].name;
#ifdef WITH_GENERATED_TABLE
        if (std::string_view(name) != TS_VERSION)
            continue;
        dfs::sys::fake_diagnostics().native_promote = false;
        assert(game_register_native_promotions(name));
        auto generated = vectors(i, false);
#endif
        cases.run(name, [&] {
            dfs::sys::fake_diagnostics().native_promote = true;
            assert(game_register_native_promotions(name));
            auto native = vectors(i, true);
#ifdef WITH_GENERATED_TABLE
            assert(generated == native);
#endif
            (void)native;
        });
        ++tested;
    }
    assert(tested != 0);
    return 0;
}

int main(int argc, char **argv) {
    test_begin();
    const int status = test_main(argc, argv);
    return test_finish() != 0 ? 1 : status;
}
