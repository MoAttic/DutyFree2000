// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
extern "C" {
#include "g_promote.h"
}
#include "g_public.h"
#include "vu/vu0_lib.h"
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace {

void set_arg(R5900Context &ctx, int i, uint32_t v) {
    int64_t ext = static_cast<int32_t>(v);
    std::memcpy(&ctx.r[4 + i], &ext, sizeof ext);
}

uint32_t get_v0(const R5900Context &ctx) {
    uint32_t v = 0;
    std::memcpy(&v, &ctx.r[2], sizeof v);
    return v;
}

bool nearf(float a, float b, float eps = 1e-5f) {
    return std::fabs(a - b) <= eps;
}

void test_vu0_matrices_and_vectors(uint8_t *ram, PS2Runtime &rt) {
    R5900Context ctx{};

    // UnitMatrix
    const uint32_t m_a = 0x10000;
    const uint32_t m_b = 0x10040;
    const uint32_t m_out = 0x10080;
    set_arg(ctx, 0, m_a);
    vu0_lib::sceVu0UnitMatrix(ram, &ctx, &rt);
    auto *fa = reinterpret_cast<float *>(ram + m_a);
    for (int i = 0; i < 16; ++i)
        assert(fa[i] == ((i % 5) == 0 ? 1.0f : 0.0f));

    // TransMatrix + InversMatrix round-trip and MulMatrix aliasing (out == b)
    const uint32_t v_off = 0x100c0;
    float off[4] = {3.0f, -4.0f, 5.0f, 99.0f};
    std::memcpy(ram + v_off, off, 16);
    set_arg(ctx, 0, m_b);
    set_arg(ctx, 1, m_a);
    set_arg(ctx, 2, v_off);
    vu0_lib::sceVu0TransMatrix(ram, &ctx, &rt);
    auto *fb = reinterpret_cast<float *>(ram + m_b);
    assert(fb[12] == 3.0f && fb[13] == -4.0f && fb[14] == 5.0f && fb[15] == 1.0f);

    // 90 deg rotation around Z + translation
    float rot[16] = {
        0.0f, 1.0f, 0.0f, 0.0f, -1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f, 2.0f,  3.0f, 4.0f, 1.0f,
    };
    std::memcpy(ram + m_a, rot, 64);
    set_arg(ctx, 0, m_b);
    set_arg(ctx, 1, m_a);
    vu0_lib::sceVu0InversMatrix(ram, &ctx, &rt);

    // Multiply m_a * m_b into m_b (aliased out == b) => identity
    set_arg(ctx, 0, m_b);
    set_arg(ctx, 1, m_a);
    set_arg(ctx, 2, m_b);
    vu0_lib::sceVu0MulMatrix(ram, &ctx, &rt);
    for (int i = 0; i < 16; ++i)
        assert(nearf(fb[i], (i % 5) == 0 ? 1.0f : 0.0f));

    // ApplyMatrix on scratchpad vector
    const uint32_t sp_in = 0x70000100;
    const uint32_t sp_out = 0x70000100; // aliased out == in
    float vin[4] = {1.0f, 2.0f, 3.0f, 1.0f};
    std::memcpy(PS2Runtime::scratchpad() + 0x100, vin, 16);
    set_arg(ctx, 0, sp_out);
    set_arg(ctx, 1, m_a);
    set_arg(ctx, 2, sp_in);
    vu0_lib::sceVu0ApplyMatrix(ram, &ctx, &rt);
    auto *vout = reinterpret_cast<float *>(PS2Runtime::scratchpad() + 0x100);
    // m_a * [1,2,3,1] = [-2+2, 1+3, 3+4, 1] = [0, 4, 7, 1]
    assert(nearf(vout[0], 0.0f) && nearf(vout[1], 4.0f) && nearf(vout[2], 7.0f) &&
           nearf(vout[3], 1.0f));

    // OuterProduct, InnerProduct, Normalize
    const uint32_t va = 0x10100, vb = 0x10110, vc = 0x10120;
    float a4[4] = {1.0f, 0.0f, 0.0f, 5.0f};
    float b4[4] = {0.0f, 1.0f, 0.0f, 7.0f};
    std::memcpy(ram + va, a4, 16);
    std::memcpy(ram + vb, b4, 16);
    set_arg(ctx, 0, vc);
    set_arg(ctx, 1, va);
    set_arg(ctx, 2, vb);
    vu0_lib::sceVu0OuterProduct(ram, &ctx, &rt);
    auto *fc = reinterpret_cast<float *>(ram + vc);
    assert(nearf(fc[0], 0.0f) && nearf(fc[1], 0.0f) && nearf(fc[2], 1.0f) && fc[3] == 0.0f);

    float d1[4] = {2.0f, 3.0f, 4.0f, 99.0f};
    float d2[4] = {5.0f, 6.0f, 7.0f, 88.0f};
    std::memcpy(ram + va, d1, 16);
    std::memcpy(ram + vb, d2, 16);
    set_arg(ctx, 0, va);
    set_arg(ctx, 1, vb);
    vu0_lib::sceVu0InnerProduct(ram, &ctx, &rt);
    assert(nearf(ctx.f[0], 2.0f * 5.0f + 3.0f * 6.0f + 4.0f * 7.0f));

    float n_in[4] = {3.0f, 4.0f, 0.0f, 12.0f};
    std::memcpy(ram + va, n_in, 16);
    set_arg(ctx, 0, vc);
    set_arg(ctx, 1, va);
    vu0_lib::sceVu0Normalize(ram, &ctx, &rt);
    assert(nearf(fc[0], 0.6f) && nearf(fc[1], 0.8f) && nearf(fc[2], 0.0f) && fc[3] == 0.0f);

    // InterVectorXYZ preserves a.w
    set_arg(ctx, 0, vc);
    set_arg(ctx, 1, va);
    set_arg(ctx, 2, vb);
    ctx.f[12] = 0.25f;
    vu0_lib::sceVu0InterVectorXYZ(ram, &ctx, &rt);
    assert(nearf(fc[0], 3.0f * 0.25f + 5.0f * 0.75f) && nearf(fc[3], 12.0f));

    // FTOI4 / ITOF4 round-trip
    float fi[4] = {1.5f, -2.25f, 3.0f, 0.5f};
    std::memcpy(ram + va, fi, 16);
    set_arg(ctx, 0, vb);
    set_arg(ctx, 1, va);
    vu0_lib::sceVu0FTOI4Vector(ram, &ctx, &rt);
    auto *ib = reinterpret_cast<int32_t *>(ram + vb);
    assert(ib[0] == 24 && ib[1] == -36 && ib[2] == 48 && ib[3] == 8);
    set_arg(ctx, 0, vc);
    set_arg(ctx, 1, vb);
    vu0_lib::sceVu0ITOF4Vector(ram, &ctx, &rt);
    assert(nearf(fc[0], 1.5f) && nearf(fc[1], -2.25f) && nearf(fc[2], 3.0f) && nearf(fc[3], 0.5f));
    (void)m_out;
}

void test_libc_and_libm(uint8_t *ram, PS2Runtime &rt) {
    R5900Context ctx{};
    const uint32_t s1 = 0x11000, s2 = 0x11080;
    std::strcpy(reinterpret_cast<char *>(ram + s1), "hello world");

    set_arg(ctx, 0, s2);
    set_arg(ctx, 1, s1);
    set_arg(ctx, 2, 16);
    vu0_lib::libc_strncpy(ram, &ctx, &rt);
    assert(get_v0(ctx) == s2);
    assert(std::memcmp(ram + s2, "hello world\0\0\0\0\0", 16) == 0);

    set_arg(ctx, 0, s1);
    set_arg(ctx, 1, s2);
    vu0_lib::libc_strcmp(ram, &ctx, &rt);
    assert(get_v0(ctx) == 0);

    set_arg(ctx, 0, s1);
    vu0_lib::libc_strlen(ram, &ctx, &rt);
    assert(get_v0(ctx) == 11);

    set_arg(ctx, 0, s1);
    set_arg(ctx, 1, 'w');
    vu0_lib::libc_strchr(ram, &ctx, &rt);
    assert(get_v0(ctx) == s1 + 6);

    set_arg(ctx, 0, s1);
    set_arg(ctx, 1, 'z');
    vu0_lib::libc_strchr(ram, &ctx, &rt);
    assert(get_v0(ctx) == 0);

    ctx.f[12] = 0.5f;
    vu0_lib::libm_sinf(ram, &ctx, &rt);
    assert(nearf(ctx.f[0], std::sin(0.5f)));
    vu0_lib::libm_cosf(ram, &ctx, &rt);
    assert(nearf(ctx.f[0], std::cos(0.5f)));
    ctx.f[12] = 9.0f;
    vu0_lib::libm_sqrtf(ram, &ctx, &rt);
    assert(nearf(ctx.f[0], 3.0f));
    ctx.f[12] = 1.0f;
    ctx.f[13] = 1.0f;
    vu0_lib::libm_atan2f(ram, &ctx, &rt);
    assert(nearf(ctx.f[0], std::atan2(1.0f, 1.0f)));
    ctx.f[12] = 2.0f;
    ctx.f[13] = 3.0f;
    vu0_lib::libm_powf(ram, &ctx, &rt);
    assert(nearf(ctx.f[0], 8.0f));

    auto set_f64 = [&](int idx, double d) {
        uint64_t bits;
        std::memcpy(&bits, &d, 8);
        std::memcpy(&ctx.r[4 + idx], &bits, 8);
    };
    auto get_f64 = [&]() {
        uint64_t bits;
        std::memcpy(&bits, &ctx.r[2], 8);
        double d;
        std::memcpy(&d, &bits, 8);
        return d;
    };
    set_f64(0, 3.5);
    set_f64(1, 2.25);
    vu0_lib::libgcc_dpadd(ram, &ctx, &rt);
    assert(get_f64() == 5.75);
    vu0_lib::libgcc_dpsub(ram, &ctx, &rt);
    assert(get_f64() == 1.25);
    vu0_lib::libgcc_dpmul(ram, &ctx, &rt);
    assert(get_f64() == 7.875);
    vu0_lib::libgcc_dpdiv(ram, &ctx, &rt);
    assert(std::fabs(get_f64() - (3.5 / 2.25)) < 1e-12);
    vu0_lib::libgcc_dpcmp(ram, &ctx, &rt);
    assert(static_cast<int32_t>(get_v0(ctx)) == 1);
    set_f64(0, -12.75);
    vu0_lib::libgcc_dptoli(ram, &ctx, &rt);
    assert(static_cast<int32_t>(get_v0(ctx)) == -12);
    vu0_lib::libgcc_dptofp(ram, &ctx, &rt);
    assert(ctx.f[0] == -12.75f);
    ctx.f[12] = 6.5f;
    vu0_lib::libgcc_fptodp(ram, &ctx, &rt);
    assert(get_f64() == 6.5);
    set_arg(ctx, 0, static_cast<uint32_t>(-42));
    vu0_lib::libgcc_litodp(ram, &ctx, &rt);
    assert(get_f64() == -42.0);
}

void test_cal_global_matrices(uint8_t *ram, PS2Runtime &rt) {
    assert(g_ps2RecompiledFunctionTableBase == 0x200000);
    assert(game_register_native_promotions("us-2.0"));
    auto fn = game_promote_lookup(0x002149B0);
    assert(fn != nullptr);

    // 2 parts: root (part 0, mtx 0, child 1, next -1) and child (part 1, mtx 1, child -1, next -1)
    const uint32_t parts = 0x12000;
    const uint32_t model = parts + 2 * 80;
    const uint32_t ob = 0x12400;
    const uint32_t mtx = 0x12500;
    std::memset(ram + parts, 0, 2 * 80);
    auto *p0 = reinterpret_cast<int8_t *>(ram + parts);
    auto *p1 = reinterpret_cast<int8_t *>(ram + parts + 80);
    p0[0] = 0;
    p0[1] = 0;
    p0[3] = 1;
    p0[4] = -1;
    p1[0] = 0;
    p1[1] = 1;
    p1[3] = -1;
    p1[4] = -1;
    uint32_t numparts = 2;
    std::memcpy(ram + model, &numparts, 4);
    std::memcpy(ram + ob, &model, 4);

    float m0[16] = {
        1.0f, 0.0f, 0.0f, 0.0f, 0.0f,  1.0f,  0.0f,  0.0f,
        0.0f, 0.0f, 1.0f, 0.0f, 10.0f, 20.0f, 30.0f, 1.0f,
    };
    float m1[16] = {
        1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 2.0f, 3.0f, 1.0f,
    };
    std::memcpy(ram + mtx, m0, 64);
    std::memcpy(ram + mtx + 64, m1, 64);

    R5900Context ctx{};
    set_arg(ctx, 0, ob);
    set_arg(ctx, 1, mtx);
    set_arg(ctx, 2, 0);
    set_arg(ctx, 3, static_cast<uint32_t>(-1));
    fn(ram, &ctx, &rt);

    auto *out1 = reinterpret_cast<float *>(ram + mtx + 64);
    assert(nearf(out1[12], 11.0f) && nearf(out1[13], 22.0f) && nearf(out1[14], 33.0f) &&
           nearf(out1[15], 1.0f));
    game_promote_clear();
}

} // namespace

static int test_main() {
    std::vector<uint8_t> ram(PS2_RAM_SIZE, 0);
    game_import_t imports{};
    PS2Runtime rt{imports};
    test_vu0_matrices_and_vectors(ram.data(), rt);
    test_libc_and_libm(ram.data(), rt);
    test_cal_global_matrices(ram.data(), rt);
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
