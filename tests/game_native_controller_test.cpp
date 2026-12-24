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

struct Version {
    const char *name;
    uint32_t gp, controllers, players, level, backface;
};
constexpr Version versions[] = {
    {"us-2.0", 0x3b47f0, 0x31c740, 0x31df68, 0x3ae760, 0x3af9d0},
    {"us-1.1", 0x3a8f70, 0x311480, 0x312ca8, 0x3a2a30, 0x3a4058},
    {"eu", 0x3cd370, 0x31cac0, 0x31e2e8, 0x3c89b0, 0x3c9c38},
};
constexpr uint32_t joyNum[] = {0x00202FF0, 0x00202D88, 0x00202FF0};
constexpr uint32_t joyFixVal[] = {0x00203088, 0x00202E20, 0x00203088};
constexpr uint32_t joyBut[] = {0x00203860, 0x00203600, 0x00203860};
constexpr uint32_t joyNewBut[] = {0x002038E8, 0x00203688, 0x002038E8};
constexpr uint32_t joyReleaseBut[] = {0x00203968, 0x00203708, 0x00203968};
constexpr uint32_t joyClearButs[] = {0x002039E8, 0x00203788, 0x002039E8};
constexpr uint32_t joyClearAll[] = {0x00203A88, 0x00203828, 0x00203A88};
constexpr uint32_t joySetCentreZone[] = {0x00203B30, 0x002038D0, 0x00203B30};
constexpr uint32_t joyGetAxis[] = {0x00203BB8, 0x00203958, 0x00203BB8};
constexpr uint32_t joySetShock[] = {0x00203CC0, 0x00203A60, 0x00203CC0};
constexpr uint32_t joyGetShockLeft[] = {0x00203D70, 0x00203B10, 0x00203D70};
constexpr uint32_t joyGetShockRight[] = {0x00203DF0, 0x00203B90, 0x00203DF0};
constexpr uint32_t joyNewButLOCAL[] = {0x00203E70, 0x00203C10, 0x00203E70};
constexpr uint32_t joyButLOCAL[] = {0x00203EA0, 0x00203C40, 0x00203EA0};
constexpr uint32_t joyGetAxisLOCAL[] = {0x00203EE0, 0x00203C80, 0x00203EE0};
constexpr uint32_t BuffAddu8[] = {0x00204060, 0x00203E00, 0x00204060};
constexpr uint32_t BuffAddu16[] = {0x00204088, 0x00203E28, 0x00204088};
constexpr uint32_t BuffAddu32[] = {0x002040B8, 0x00203E58, 0x002040B8};
constexpr uint32_t BuffAddfloat[] = {0x002040E8, 0x00203E88, 0x002040E8};
constexpr uint32_t BuffRemoveu8[] = {0x00204118, 0x00203EB8, 0x00204118};
constexpr uint32_t BuffRemoveu16[] = {0x00204140, 0x00203EE0, 0x00204140};
constexpr uint32_t BuffRemoveu32[] = {0x00204170, 0x00203F10, 0x00204170};
constexpr uint32_t BuffRemovefloat[] = {0x002041A0, 0x00203F40, 0x002041A0};
constexpr uint32_t calcfloorheight[] = {0x0027C4A8, 0x00279470, 0x0027C7D0};
constexpr uint32_t DistFromWallSq[] = {0x0027CB68, 0x00279B30, 0x0027CE90};

enum Return { None, Integer, Float };
static void vectors(unsigned index) {
    auto v = versions[index];
    std::vector<uint8_t> ram(PS2_RAM_SIZE);
#ifdef WITH_GENERATED_TABLE
    std::vector<uint8_t> reference;
#endif
    PS2Runtime runtime(shim_imports());
    constexpr unsigned sp = 0x100000;
    unsigned calls = 0;
    auto word = [&](unsigned p, uint32_t x) { std::memcpy(&ram[p], &x, 4); };
    auto word_at = [&](unsigned p) {
        uint32_t x;
        std::memcpy(&x, &ram[p], 4);
        return x;
    };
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
        R5900Context start{};
        start.r[16] = _mm_set1_epi32(0x12345678);
        start.f[20] = -7.5f;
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
            dfs::sys::fake_diagnostics().native_promote = native;
            assert(game_register_native_promotions(v.name));
            assert(bool(game_promote_lookup(target)) == native);
            auto ctx = start;
            runtime.rdram = mem.data();
            assert(runtime.dispatchGuestBranch(mem.data(), &ctx,
                                               {target | 0x80000000, 0, 0,
                                                PS2Runtime::GuestBranchKind::DirectCall,
                                                "controller"}));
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

    // Only the first eight physical ports count. Player two maps to a
    // different pad in network play and in local-only queries.
    for (unsigned i : {0u, 5u, 7u, 8u})
        word(v.controllers + i * 384 + 272, 99);
    assert(run(joyNum, Integer, {}) == 3);
    word(v.level, 1);
    word(v.level + 4, 2);
    word(v.players + 4, 5);
    word(v.players + 8, 7);
    word(v.players + 16, 8);
    auto pad = v.controllers + 8 * 384;
    auto local = v.controllers + 7 * 384;
    word(local + 288, 0x52);
    word(local + 292, 0x12);
    word(local + 340, 0x10);
    word(pad + 288, 0x800000ff);
    word(pad + 292, 0x13579);
    word(pad + 296, 0x1234);
    word(pad + 340, 0x4);
    word(v.controllers + 5 * 384 + 288, 0x70);
    assert(run(joyBut, Integer, {1}) == 0x70);
    assert(run(joyBut, Integer, {2}) == int32_t(0x800000fb));
    assert(run(joyNewBut, Integer, {2}) == 0x13579);
    assert(run(joyReleaseBut, Integer, {2}) == 0x1234);
    assert(run(joyButLOCAL, Integer, {2}) == 0x42);
    assert(run(joyNewButLOCAL, Integer, {2}) == 0x12);
    run(joyClearButs, None, {2, 0x71});
    assert(word_at(pad + 340) == 0x75 && word_at(pad + 292) == 0x13508);
    run(joySetShock, None, {2, 255, 37});
    assert(run(joyGetShockLeft, Integer, {2}) == 127);
    assert(run(joyGetShockRight, Integer, {2}) == 37);
    run(joySetShock, None, {2, 0xffffffff, 128});
    assert(ram[pad + 321] == 255 && ram[pad + 320] == 127);
    run(joySetCentreZone, None, {2}, {0.25f});
    expect(pad + 316, {0.25f});
    for (unsigned val : {0u, 96u, 128u, 159u, 192u, 255u})
        for (float centre : {0.0f, 0.25f, 1.0f})
            run(joyFixVal, Float, {val}, {centre});
    assert(run(joyFixVal, Float, {96}, {0.25f}) == bits(0));
    assert(run(joyFixVal, Float, {255}, {0.25f}) == bits(1));
    unsigned values[] = {255, 0, 96, 0};
    float axes[] = {1, -0.0f, -1, 1, 0};
    for (unsigned i = 0; i < 4; ++i) {
        word(pad + 300 + 4 * i, values[i]);
        word(local + 300 + 4 * i, 128);
    }
    for (unsigned i = 0; i <= 4; ++i) {
        assert(run(joyGetAxis, Float, {2, i}) == bits(axes[i]));
        assert(run(joyGetAxisLOCAL, Float, {2, i}) == bits(i & 1 ? -0.0f : 0.0f));
    }
    run(joyClearAll, None, {2});
    assert(word_at(pad + 340) == 0xffff && word_at(pad + 292) == 0x10000);
    for (unsigned i = 0; i < 4; ++i)
        assert(word_at(pad + 300 + 4 * i) == 128);
    word(v.level, 102);
    assert(run(joyBut, Integer, {2}) == 0x42);

    constexpr unsigned cursor = 0x100;
    for (unsigned data = 0x200; data < 0x204; ++data) {
        word(cursor, data);
        ram[data - 1] = ram[data + 11] = 0x55;
        run(BuffAddu8, None, {cursor, 0x1fe});
        run(BuffAddu16, None, {cursor, 0x1fedc});
        run(BuffAddu32, None, {cursor, 0x89abcdef});
        run(BuffAddfloat, None, {cursor}, {-0.0f});
        assert(word_at(cursor) == data + 11 && ram[data - 1] == 0x55 && ram[data + 11] == 0x55);
        assert(ram[data] == 0xfe && ram[data + 1] == 0xdc && ram[data + 2] == 0xfe);
        word(cursor, data);
        assert(run(BuffRemoveu8, Integer, {cursor}) == 0xfe);
        assert(run(BuffRemoveu16, Integer, {cursor}) == 0xfedc);
        assert(run(BuffRemoveu32, Integer, {cursor}) == int32_t(0x89abcdef));
        assert(run(BuffRemovefloat, Float, {cursor}) == bits(-0.0f));
        assert(word_at(cursor) == data + 11);
    }

    constexpr unsigned a = 0x300, b = 0x400, c = 0x500, normal = 0x600;
    put(a, {0, 1, 0});
    put(b, {2, 5, 0});
    put(c, {0, 7, 2});
    assert(run(calcfloorheight, Float, {a, b, c}, {1, 1}) == bits(6));
    put(c, {0.3f, -4.1f, 2.9f});
    run(calcfloorheight, Float, {a, b, c}, {1.3f, -5.7f});
    run(calcfloorheight, Float, {a, b, b}, {0, 0});
    put(v.backface, {12345});
    put(b, {0, 0, 0, 0, 0, 4, 0, 0});
    put(a, {2, 5, -2});
    put(normal, {9, 9});
    assert(run(DistFromWallSq, Float, {a, b, normal}, {0, 4}) == bits(4));
    expect(normal, {9, 9});
    assert(run(DistFromWallSq, Float, {a, b, normal}, {0, 5}) == bits(4));
    expect(normal, {0, -1});
    put(a, {5, 5, -2});
    assert(run(DistFromWallSq, Float, {a, b, 0}, {0, 10}) == bits(5));
    put(a, {-1, 5, -2});
    assert(run(DistFromWallSq, Float, {a, b, 0}, {0, 10}) == bits(5));
    put(a, {1, 5, 2});
    assert(run(DistFromWallSq, Float, {a, b, normal}, {0, 10}) == bits(12345));
    put(b, {0, -1, 0, 1, 0, 2, 0, 5});
    run(DistFromWallSq, Float, {a, b, normal}, {0, 10});
    expect(normal, {0.8f, -0.6f});
    put(b, {0, 0, 0, 0, 0, 0, 0, 0});
    run(DistFromWallSq, Float, {a, b, normal}, {0, 10});
    std::printf("%s controller vectors=%u\n", v.name, calls);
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
