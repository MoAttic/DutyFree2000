// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "fakes/fake_diagnostics.h"
extern "C" {
#include "g_rng.h"
}
#include "ps2_runtime.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <string_view>
#include <vector>

#ifndef WITH_GENERATED_TABLE
#include "native_table.h"

static void fallback(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ctx->r[2] = _mm_cvtsi32_si128(42);
    ctx->pc = getRegU32(ctx, 31);
}
#endif

// Independent expectations from the three Decomp symbol maps.
struct Version {
    const char *name;
    uint32_t gp, crc, seed;
};
constexpr Version versions[] = {
    {"us-2.0", 0x3b47f0, 0x3755c0, 0x3afc70},
    {"us-1.1", 0x3a8f70, 0x36a540, 0x3a4378},
    {"eu", 0x3cd370, 0x375980, 0x3c9ed8},
};

constexpr uint32_t crcCalc[] = {0x002B3D00, 0x002B0378, 0x002B4068};
constexpr uint32_t crcCheck[] = {0x002B3D50, 0x002B03C8, 0x002B40B8};
constexpr uint32_t PowerOf2[] = {0x002B48C0, 0x002B0F38, 0x002B4C28};
constexpr uint32_t matrixSetTrans[] = {0x002B4E98, 0x002B1510, 0x002B5200};
constexpr uint32_t calInbetweenMatrix[] = {0x002B5C08, 0x002B2280, 0x002B5F70};
constexpr uint32_t quaternionInvert[] = {0x002B4780, 0x002B0DF8, 0x002B4AE8};
constexpr uint32_t newrnd2[] = {0x002B6888, 0x002B2F00, 0x002B6BF0};
constexpr uint32_t newrnd[] = {0x002B68D0, 0x002B2F48, 0x002B6C38};
constexpr uint32_t newrndseed[] = {0x002B68F8, 0x002B2F70, 0x002B6C60};

static void vectors(unsigned index, bool native) {
    auto version = versions[index];
    std::vector<uint8_t> ram(PS2_RAM_SIZE);
    const auto imports = shim_imports();
    PS2Runtime runtime(imports);
    runtime.rdram = ram.data();
    R5900Context ctx;
    unsigned calls = 0;
    auto run = [&](const uint32_t *addresses, uint32_t a, uint32_t b = 0, uint32_t c = 0,
                   std::initializer_list<float> floats = {}) {
        uint32_t target = addresses[index];
        assert(bool(game_promote_lookup(target)) == native);
        ctx = R5900Context{};
        ctx.pc = target;
        ctx.r[28] = _mm_cvtsi32_si128(version.gp);
        ctx.r[29] = _mm_cvtsi32_si128(0x100000);
        ctx.r[31] = _mm_cvtsi32_si128(0x1234);
        int reg = 4;
        for (uint32_t value : {a, b, c})
            ctx.r[reg++] = _mm_cvtsi64_si128(static_cast<int32_t>(value));
        reg = 12;
        for (float value : floats)
            ctx.f[reg++] = value;
        assert(runtime.dispatchGuestBranch(
            ram.data(), &ctx,
            {target | 0x80000000, 0, 0, PS2Runtime::GuestBranchKind::DirectCall, "util"}));
        assert(ctx.pc == 0x1234);
        ++calls;
        return _mm_cvtsi128_si64(ctx.r[2]);
    };
    auto put = [&](unsigned addr, std::initializer_list<float> values) {
        std::memcpy(&ram[addr], values.begin(), values.size() * sizeof(float));
    };
    auto expect = [&](unsigned addr, std::initializer_list<float> values) {
        assert(!std::memcmp(&ram[addr], values.begin(), values.size() * sizeof(float)));
    };
    auto word = [&](unsigned addr) {
        uint32_t value;
        std::memcpy(&value, &ram[addr], sizeof value);
        return value;
    };

    assert(run(PowerOf2, 1) == 0);
    assert(run(PowerOf2, 17) == 5);
    assert(run(PowerOf2, 0x7fffffff) == 31);
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t crc = i;
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
        std::memcpy(&ram[version.crc + 4 * i], &crc, sizeof crc);
    }
    constexpr uint32_t data = PS2_RAM_SIZE - 9;
    std::memcpy(&ram[data], "123456789", 9);
    assert(run(crcCalc, data, 0) == 0);
    assert(run(crcCalc, data | 0xa0000000, 9) == static_cast<int32_t>(0xcbf43926));
    assert(run(crcCheck, data, 9, 0xcbf43926) == 1);
    assert(run(crcCheck, data, 9, 0) == 0);

    run(newrndseed, UINT32_MAX);
    assert(!word(version.seed) && word(version.seed + 4) == 1);
    assert(run(newrnd2, 0) == static_cast<int32_t>(0x80000800));
    assert(word(version.seed) == 0x80000800 && !word(version.seed + 8));
    run(newrndseed, 0);
    assert(run(newrnd, 0) == 0x1000);
    assert(word(version.seed + 4) == 1 && word(version.seed + 8) == 1);
    run(newrndseed, 4);
    assert(word(version.seed) == 5 && !word(version.seed + 8));

    // A pinned seed controls the draws the promoted dispatch makes, so a seeded rerun replays the
    // guest generator.
    game_rng_reseed(7, 1);
    uint32_t pinned = 0;
    assert(game_rng_pinned(&pinned));
    run(newrndseed, 123456);
    assert(word(version.seed) == pinned + 1 && !word(version.seed + 8));
    const uint64_t draws_before = game_rng_draws();
    const auto first_draw = run(newrnd, 0), second_draw = run(newrnd2, 0);
    assert(game_rng_draws() == draws_before + 2);
    run(newrndseed, 0xdeadbeef);
    assert(run(newrnd, 0) == first_draw && run(newrnd2, 0) == second_draw);
    game_rng_reseed(7, 0);
    run(newrndseed, 123456);
    assert(word(version.seed) == 123457);

    constexpr unsigned m = 0x100, out = 0x300;
    put(m, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1});
    run(matrixSetTrans, m | 0x80000000, 0, 0, {3, 4, 5});
    expect(m + 48, {3, 4, 5, 1});
    put(m, {1, 2, 3, 4});
    run(quaternionInvert, out, m);
    expect(out, {-1, -2, -3, 4});
    if (native) {
        // The guest passes scratch memory to matrix routines. Exercise both
        // ends of the window through EE stores, promoted code and EE loads.
        constexpr uint32_t input = 0x70000000, output = 0x70003fc0;
        for (unsigned i = 0; i < 64; i += 4)
            runtime.Store32(ram.data(), &ctx, input + i, word(m + i));
        run(calInbetweenMatrix, 0, input, output, {0});
        for (unsigned i = 0; i < 64; i += 4)
            assert(runtime.Load32(ram.data(), &ctx, output + i) == word(m + i));
    }
    std::printf("%s native=%d vectors=%u\n", version.name, native, calls);
}

static int test_main(int argc, char **argv) {
    if (argc > 1) {
        dfs::sys::fake_diagnostics().native_promote = true;
        assert(game_register_native_promotions("us-2.0"));
        const auto imports = shim_imports();
        PS2Runtime runtime(imports);
        R5900Context ctx;
        std::vector<uint8_t> ram(PS2_RAM_SIZE);
        ctx.r[4] = _mm_cvtsi32_si128(PS2_RAM_SIZE - 4);
        ctx.r[5] = _mm_cvtsi32_si128(5);
        uint32_t target = crcCalc[0];
        if (std::string_view(argv[1]) != "overrun") {
            target = calInbetweenMatrix[0];
            const uint32_t address = std::strtoul(argv[1], nullptr, 16);
            ctx.r[5] = _mm_cvtsi32_si128(0x1000);
            ctx.r[6] = _mm_cvtsi32_si128(address);
        }
        runtime.dispatchGuestBranch(
            ram.data(), &ctx, {target, 0, 0, PS2Runtime::GuestBranchKind::DirectCall, "overrun"});
        return 1;
    }
    assert(!game_register_native_promotions("unknown"));
    for (unsigned i = 0; i < std::size(versions); ++i) {
        auto name = versions[i].name;
#ifdef WITH_GENERATED_TABLE
        if (std::string_view(name) != TS_VERSION)
            continue;
#endif
        dfs::sys::fake_diagnostics().native_promote = true;
        assert(game_register_native_promotions(name));
        assert(game_promote_lookup(PowerOf2[i]));
        dfs::sys::fake_diagnostics().native_promote = false;
        assert(game_register_native_promotions(name));
        assert(!game_promote_lookup(PowerOf2[i]));
#ifdef WITH_GENERATED_TABLE
        vectors(i, false);
#else
        auto target = PowerOf2[i];
        g_ps2RecompiledFunctionTable[(target - g_ps2RecompiledFunctionTableBase) / 4] = fallback;
        R5900Context ctx;
        uint8_t ram[1]{};
        PS2Runtime runtime(shim_imports());
        assert(runtime.dispatchGuestBranch(
            ram, &ctx, {target, 0, 0, PS2Runtime::GuestBranchKind::DirectCall, "fallback"}));
        assert(getRegU32(&ctx, 2) == 42);
#endif
        dfs::sys::fake_diagnostics().native_promote = true;
        assert(game_register_native_promotions(name));
        vectors(i, true);
    }
    return 0;
}

int main(int argc, char **argv) {
    test_begin();
    const int status = test_main(argc, argv);
    return test_finish() != 0 ? 1 : status;
}
