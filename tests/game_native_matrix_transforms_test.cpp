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
constexpr uint32_t calInbetweenMatrix[] = {0x002B5C08, 0x002B2280, 0x002B5F70};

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
    constexpr unsigned a = 0x100, b = 0x200, c = 0x300, norm = 0x600;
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

    put(a, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 2, 3, 1});
    run(calInbetweenMatrix, {b, a, c}, {0});
    expect(c, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 2, 3, 1});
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
