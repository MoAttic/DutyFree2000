// SPDX-License-Identifier: GPL-3.0-or-later
// The triangle rasterizer and the modulated span fast path of the GS drawing backend.
#include "gs/gs_draw_setup.h"
#include "gs/gs_draw_sprite_sample.h"
#include "gs/gs_draw_write.h"
#include <algorithm>
#include <bit>
#include <cmath>

namespace dfs::gs_draw {
namespace {
/** Draws one scanline span of a modulated indexed or lifted texture. The template flags pick the
 * blend, the depth test and the depth write, and a four pixel wide path covers the common 16 bit
 * frame. */
template <bool SourceOnly, bool Frame16, bool CheckZ, bool WriteZ, bool Depth16>
inline void draw_modulated_span(const Target &T, const Scanline &line,
                                const __m128 *DFS_RESTRICT palette_f, int x_start, int x_end, int y,
                                __m128 vc, __m128 vdc, double zf, double dz, float s, float t,
                                float q, float ds, float dt, float dq, bool uv, bool unit_alpha) {
    const __m128 vzero = _mm_setzero_ps();
    const __m128 v255 = _mm_set1_ps(255.f);
    const double zmax_d = static_cast<double>(T.zmax);
    [[maybe_unused]] uint16_t *DFS_RESTRICT const vram16 = vram16_ptr();
    const bool z_in_range = [&] {
        if constexpr (!(CheckZ || WriteZ))
            return true;
        const double zf_end = zf + static_cast<double>(x_end - x_start) * dz;
        return zf >= 0.0 && zf <= zmax_d && zf_end >= 0.0 && zf_end <= zmax_d;
    }();
    const bool fast_no_dither = SourceOnly && !T.dither && T.colclamp && !T.fba;
    const bool fast_repeat_level =
        T.tex.single_filter && T.tex.wms == 0 && T.tex.wmt == 0 && T.tex.levels[0].fast_repeat;
    alignas(16) __m128i dither_vec[4];
    if constexpr (SourceOnly) {
        if (T.dither) {
            const int *dr = T.dither_matrix[y & 3];
            dither_vec[0] = _mm_set1_epi32(dr[0]);
            dither_vec[1] = _mm_set1_epi32(dr[1]);
            dither_vec[2] = _mm_set1_epi32(dr[2]);
            dither_vec[3] = _mm_set1_epi32(dr[3]);
        }
    }
    uint64_t samples = 0, zfail = 0, drawn = 0;
    if constexpr (SourceOnly && Frame16) {
        if (fast_no_dither && z_in_range && !uv) [[likely]] {
            const float w0 = static_cast<float>(T.tex.levels[0].w);
            const float h0 = static_cast<float>(T.tex.levels[0].h);
            const uint32_t f_hbase = line.frame.half_base;
            const uint16_t *DFS_RESTRICT const f_hoff = line.frame.half_offsets;
            const uint32_t d_hbase = line.depth.half_base;
            const uint16_t *DFS_RESTRICT const d_hoff = line.depth.half_offsets;
            int x = x_start;
            if constexpr (Depth16 || (!CheckZ && !WriteZ)) {
                const __m128 vone = _mm_set1_ps(1.0f);
                const __m128 vw0 = _mm_set1_ps(w0);
                const __m128 vh0 = _mm_set1_ps(h0);
                if (fast_repeat_level) {
                    const __m128 vhalf = _mm_set1_ps(0.5f);
                    const __m128 vneg_lim = _mm_set1_ps(-1073741824.0f);
                    const __m128 vpos_lim = _mm_set1_ps(1073741824.0f);
                    const TexLevel &l0 = T.tex.levels[0];
                    const uint8_t *DFS_RESTRICT const base8 =
                        reinterpret_cast<const uint8_t *>(gs_vram) + l0.tbp_bytes;
                    const uint16_t *DFS_RESTRICT const cols = l0.col_lut;
                    const uint16_t *DFS_RESTRICT const rhi = l0.row_hi_lut;
                    const __m128i vmask_u = _mm_set1_epi32(l0.mask_u);
                    const __m128i vmask_v = _mm_set1_epi32(l0.mask_v);
                    const __m128i vones_i = _mm_set1_epi32(1);
                    for (; x + 3 <= x_end; x += 4) {
                        const __m128 vc0 = vc;
                        const __m128 vc1 = _mm_add_ps(vc0, vdc);
                        const __m128 vc2 = _mm_add_ps(vc1, vdc);
                        const __m128 vc3 = _mm_add_ps(vc2, vdc);
                        vc = _mm_add_ps(vc3, vdc);
                        const float s0 = s, s1 = s0 + ds, s2 = s1 + ds, s3 = s2 + ds;
                        s = s3 + ds;
                        const float t0 = t, t1 = t0 + dt, t2 = t1 + dt, t3 = t2 + dt;
                        t = t3 + dt;
                        const float q0 = q, q1 = q0 + dq, q2 = q1 + dq, q3 = q2 + dq;
                        q = q3 + dq;
                        uint32_t z4[4]{}, dhalf4[4]{};
                        int pass_mask = 0xF;
                        if constexpr (CheckZ || WriteZ) {
                            const double z0 = zf, z1 = z0 + dz, z2 = z1 + dz, z3 = z2 + dz;
                            zf = z3 + dz;
                            z4[0] = static_cast<uint32_t>(z0);
                            z4[1] = static_cast<uint32_t>(z1);
                            z4[2] = static_cast<uint32_t>(z2);
                            z4[3] = static_cast<uint32_t>(z3);
                            dhalf4[0] = (d_hbase + (((x + 0) >> 6) << 12) + d_hoff[(x + 0) & 63]) &
                                        0x1fffffu;
                            dhalf4[1] = (d_hbase + (((x + 1) >> 6) << 12) + d_hoff[(x + 1) & 63]) &
                                        0x1fffffu;
                            dhalf4[2] = (d_hbase + (((x + 2) >> 6) << 12) + d_hoff[(x + 2) & 63]) &
                                        0x1fffffu;
                            dhalf4[3] = (d_hbase + (((x + 3) >> 6) << 12) + d_hoff[(x + 3) & 63]) &
                                        0x1fffffu;
                            if constexpr (CheckZ) {
                                pass_mask = (z4[0] >= vram16[dhalf4[0]] ? 1 : 0) |
                                            (z4[1] >= vram16[dhalf4[1]] ? 2 : 0) |
                                            (z4[2] >= vram16[dhalf4[2]] ? 4 : 0) |
                                            (z4[3] >= vram16[dhalf4[3]] ? 8 : 0);
                                if (!pass_mask) {
                                    zfail += 4;
                                    continue;
                                }
                                zfail += static_cast<uint64_t>(
                                    4 - std::popcount(static_cast<unsigned>(pass_mask)));
                            }
                        }
                        const __m128 vs4 = _mm_set_ps(s3, s2, s1, s0);
                        const __m128 vt4 = _mm_set_ps(t3, t2, t1, t0);
                        const __m128 vq4 = _mm_set_ps(q3, q2, q1, q0);
                        const __m128 viq4 =
                            _mm_and_ps(_mm_cmpneq_ps(vq4, vzero), _mm_div_ps(vone, vq4));
                        const __m128 vu4 = _mm_mul_ps(_mm_mul_ps(vs4, viq4), vw0);
                        const __m128 vv4 = _mm_mul_ps(_mm_mul_ps(vt4, viq4), vh0);
                        const __m128 vcs[4] = {vc0, vc1, vc2, vc3};
                        const __m128 ok4 = _mm_and_ps(
                            _mm_and_ps(_mm_cmpge_ps(vu4, vneg_lim), _mm_cmple_ps(vu4, vpos_lim)),
                            _mm_and_ps(_mm_cmpge_ps(vv4, vneg_lim), _mm_cmple_ps(vv4, vpos_lim)));
                        if (_mm_movemask_ps(ok4) == 0xF) [[likely]] {
                            const __m128 vu_s = _mm_sub_ps(vu4, vhalf);
                            const __m128 vv_s = _mm_sub_ps(vv4, vhalf);
                            const __m128 vfx = _mm_floor_ps(vu_s);
                            const __m128 vfy = _mm_floor_ps(vv_s);
                            const __m128 vfu = _mm_sub_ps(vu_s, vfx);
                            const __m128 vfv = _mm_sub_ps(vv_s, vfy);
                            const __m128i vix = _mm_cvttps_epi32(vfx);
                            const __m128i viy = _mm_cvttps_epi32(vfy);
                            alignas(16) int x0_4[4], x1_4[4], y0_4[4], y1_4[4];
                            alignas(16) float fu_4[4], fv_4[4];
                            _mm_store_si128(reinterpret_cast<__m128i *>(x0_4),
                                            _mm_and_si128(vix, vmask_u));
                            _mm_store_si128(reinterpret_cast<__m128i *>(x1_4),
                                            _mm_and_si128(_mm_add_epi32(vix, vones_i), vmask_u));
                            _mm_store_si128(reinterpret_cast<__m128i *>(y0_4),
                                            _mm_and_si128(viy, vmask_v));
                            _mm_store_si128(reinterpret_cast<__m128i *>(y1_4),
                                            _mm_and_si128(_mm_add_epi32(viy, vones_i), vmask_v));
                            _mm_store_ps(fu_4, vfu);
                            _mm_store_ps(fv_4, vfv);
                            for (int k = 0; k < 4; ++k) {
                                if (!(pass_mask & (1 << k)))
                                    continue;
                                const __m128 tex = linear8_repeat_precomputed(
                                    base8, cols, rhi, palette_f, x0_4[k], x1_4[k], y0_4[k], y1_4[k],
                                    fu_4[k], fv_4[k], samples);
                                const auto scaled = _mm_mul_ps(tex, vcs[k]);
                                const auto color = _mm_min_ps(_mm_max_ps(scaled, vzero), v255);
                                const int xk = x + k;
                                const uint32_t fhalf =
                                    (f_hbase + ((xk >> 6) << 12) + f_hoff[xk & 63]) & 0x1fffffu;
                                write_source_only_half16(vram16, fhalf, color, unit_alpha);
                                if constexpr (WriteZ)
                                    vram16[dhalf4[k]] = static_cast<uint16_t>(z4[k]);
                                ++drawn;
                            }
                            continue;
                        }
                        alignas(16) float u_4[4], v_4[4];
                        _mm_store_ps(u_4, vu4);
                        _mm_store_ps(v_4, vv4);
                        for (int k = 0; k < 4; ++k) {
                            if (!(pass_mask & (1 << k)))
                                continue;
                            float u = u_4[k], v = v_4[k];
                            __m128 tex;
                            if (!std::isfinite(u) || !std::isfinite(v)) [[unlikely]] {
                                tex = vzero;
                            } else {
                                u = std::clamp(u, -1073741824.0f, 1073741824.0f);
                                v = std::clamp(v, -1073741824.0f, 1073741824.0f);
                                tex = linear8_repeat_level(l0, palette_f, u, v, samples);
                            }
                            const auto scaled = _mm_mul_ps(tex, vcs[k]);
                            const auto color = _mm_min_ps(_mm_max_ps(scaled, vzero), v255);
                            const int xk = x + k;
                            const uint32_t fhalf =
                                (f_hbase + ((xk >> 6) << 12) + f_hoff[xk & 63]) & 0x1fffffu;
                            write_source_only_half16(vram16, fhalf, color, unit_alpha);
                            if constexpr (WriteZ)
                                vram16[dhalf4[k]] = static_cast<uint16_t>(z4[k]);
                            ++drawn;
                        }
                    }
                } else {
                    const bool lifted_single = T.tex.lifted && T.tex.single_filter;
                    const __m128 vneg_lim = _mm_set1_ps(-1073741824.0f);
                    const __m128 vpos_lim = _mm_set1_ps(1073741824.0f);
                    const TexLevel &lift0 = T.tex.levels[0];
                    const bool lifted_axes = lifted_single && T.tex.wms <= 1 && T.tex.wmt <= 1;
                    const bool lifted_clamp_u = T.tex.wms == 1, lifted_clamp_v = T.tex.wmt == 1;
                    const uint32_t *DFS_RESTRICT const lift_texels = lift0.lift;
                    const size_t lift_w = static_cast<size_t>(lift0.w);
                    const __m128i vlift_wm1 = _mm_set1_epi32(lift0.w - 1);
                    const __m128i vlift_hm1 = _mm_set1_epi32(lift0.h - 1);
                    for (; x + 3 <= x_end; x += 4) {
                        const __m128 vc0 = vc;
                        const __m128 vc1 = _mm_add_ps(vc0, vdc);
                        const __m128 vc2 = _mm_add_ps(vc1, vdc);
                        const __m128 vc3 = _mm_add_ps(vc2, vdc);
                        vc = _mm_add_ps(vc3, vdc);
                        const float s0 = s, s1 = s0 + ds, s2 = s1 + ds, s3 = s2 + ds;
                        s = s3 + ds;
                        const float t0 = t, t1 = t0 + dt, t2 = t1 + dt, t3 = t2 + dt;
                        t = t3 + dt;
                        const float q0 = q, q1 = q0 + dq, q2 = q1 + dq, q3 = q2 + dq;
                        q = q3 + dq;
                        uint32_t z4[4]{}, dhalf4[4]{};
                        int pass_mask = 0xF;
                        if constexpr (CheckZ || WriteZ) {
                            const double z0 = zf, z1 = z0 + dz, z2 = z1 + dz, z3 = z2 + dz;
                            zf = z3 + dz;
                            z4[0] = static_cast<uint32_t>(z0);
                            z4[1] = static_cast<uint32_t>(z1);
                            z4[2] = static_cast<uint32_t>(z2);
                            z4[3] = static_cast<uint32_t>(z3);
                            dhalf4[0] = (d_hbase + (((x + 0) >> 6) << 12) + d_hoff[(x + 0) & 63]) &
                                        0x1fffffu;
                            dhalf4[1] = (d_hbase + (((x + 1) >> 6) << 12) + d_hoff[(x + 1) & 63]) &
                                        0x1fffffu;
                            dhalf4[2] = (d_hbase + (((x + 2) >> 6) << 12) + d_hoff[(x + 2) & 63]) &
                                        0x1fffffu;
                            dhalf4[3] = (d_hbase + (((x + 3) >> 6) << 12) + d_hoff[(x + 3) & 63]) &
                                        0x1fffffu;
                            if constexpr (CheckZ) {
                                pass_mask = (z4[0] >= vram16[dhalf4[0]] ? 1 : 0) |
                                            (z4[1] >= vram16[dhalf4[1]] ? 2 : 0) |
                                            (z4[2] >= vram16[dhalf4[2]] ? 4 : 0) |
                                            (z4[3] >= vram16[dhalf4[3]] ? 8 : 0);
                                if (!pass_mask) {
                                    zfail += 4;
                                    continue;
                                }
                                zfail += static_cast<uint64_t>(
                                    4 - std::popcount(static_cast<unsigned>(pass_mask)));
                            }
                        }
                        const __m128 vs4 = _mm_set_ps(s3, s2, s1, s0);
                        const __m128 vt4 = _mm_set_ps(t3, t2, t1, t0);
                        const __m128 vq4 = _mm_set_ps(q3, q2, q1, q0);
                        const __m128 viq4 =
                            _mm_and_ps(_mm_cmpneq_ps(vq4, vzero), _mm_div_ps(vone, vq4));
                        const __m128 vu4 = _mm_mul_ps(_mm_mul_ps(vs4, viq4), vw0);
                        const __m128 vv4 = _mm_mul_ps(_mm_mul_ps(vt4, viq4), vh0);
                        const __m128 vcs[4] = {vc0, vc1, vc2, vc3};
                        alignas(16) float u_4[4], v_4[4];
                        const float q_4[4] = {q0, q1, q2, q3};
                        _mm_store_ps(u_4, vu4);
                        _mm_store_ps(v_4, vv4);
                        // A lifted single level texture with all four coordinates finite and
                        // inside the clamp range reads its taps with no per pixel checks. The
                        // clamp is the identity there, so the texel is the one the generic
                        // sampler returns.
                        const bool lifted_direct =
                            lifted_single &&
                            _mm_movemask_ps(_mm_and_ps(_mm_and_ps(_mm_cmpge_ps(vu4, vneg_lim),
                                                                  _mm_cmple_ps(vu4, vpos_lim)),
                                                       _mm_and_ps(_mm_cmpge_ps(vv4, vneg_lim),
                                                                  _mm_cmple_ps(vv4, vpos_lim)))) ==
                                0xF;
                        // The floor, the wrap and the four tap indices of the whole group come out
                        // of vector math, and each lane then reads its taps from the lift.
                        alignas(16) int lx0[4], lx1[4], ly0[4], ly1[4];
                        alignas(16) float lfu[4], lfv[4];
                        if (lifted_direct && lifted_axes) {
                            const __m128 vu_s = _mm_sub_ps(vu4, _mm_set1_ps(0.5f));
                            const __m128 vv_s = _mm_sub_ps(vv4, _mm_set1_ps(0.5f));
                            const __m128 vfx = _mm_floor_ps(vu_s);
                            const __m128 vfy = _mm_floor_ps(vv_s);
                            _mm_store_ps(lfu, _mm_sub_ps(vu_s, vfx));
                            _mm_store_ps(lfv, _mm_sub_ps(vv_s, vfy));
                            const __m128i vix = _mm_cvttps_epi32(vfx);
                            const __m128i viy = _mm_cvttps_epi32(vfy);
                            const __m128i vone_i = _mm_set1_epi32(1);
                            const __m128i vix1 = _mm_add_epi32(vix, vone_i);
                            const __m128i viy1 = _mm_add_epi32(viy, vone_i);
                            __m128i wx0, wx1, wy0, wy1;
                            if (lifted_clamp_u) {
                                wx0 = _mm_min_epi32(_mm_max_epi32(vix, _mm_setzero_si128()),
                                                    vlift_wm1);
                                wx1 = _mm_min_epi32(_mm_max_epi32(vix1, _mm_setzero_si128()),
                                                    vlift_wm1);
                            } else {
                                wx0 = _mm_and_si128(vix, vlift_wm1);
                                wx1 = _mm_and_si128(vix1, vlift_wm1);
                            }
                            if (lifted_clamp_v) {
                                wy0 = _mm_min_epi32(_mm_max_epi32(viy, _mm_setzero_si128()),
                                                    vlift_hm1);
                                wy1 = _mm_min_epi32(_mm_max_epi32(viy1, _mm_setzero_si128()),
                                                    vlift_hm1);
                            } else {
                                wy0 = _mm_and_si128(viy, vlift_hm1);
                                wy1 = _mm_and_si128(viy1, vlift_hm1);
                            }
                            _mm_store_si128(reinterpret_cast<__m128i *>(lx0), wx0);
                            _mm_store_si128(reinterpret_cast<__m128i *>(lx1), wx1);
                            _mm_store_si128(reinterpret_cast<__m128i *>(ly0), wy0);
                            _mm_store_si128(reinterpret_cast<__m128i *>(ly1), wy1);
                            // Four pixels with a fractional u and v on every lane and no Z fail
                            // take the channel major path. Its float steps are the ones bilinear_f
                            // and the scalar modulate, clamp and pack take, so the 16 bit result is
                            // the same. A lane with fu or fv of 0 keeps the scalar two tap form.
                            const __m128 vfu_l = _mm_load_ps(lfu);
                            const __m128 vfv_l = _mm_load_ps(lfv);
                            if (pass_mask == 0xF &&
                                _mm_movemask_ps(_mm_or_ps(_mm_cmpeq_ps(vfu_l, vzero),
                                                          _mm_cmpeq_ps(vfv_l, vzero))) == 0) {
                                const auto tap = [&](const int *xs, const int *ys) {
                                    return _mm_set_epi32(
                                        static_cast<int>(
                                            lift_texels[static_cast<size_t>(ys[3]) * lift_w +
                                                        xs[3]]),
                                        static_cast<int>(
                                            lift_texels[static_cast<size_t>(ys[2]) * lift_w +
                                                        xs[2]]),
                                        static_cast<int>(
                                            lift_texels[static_cast<size_t>(ys[1]) * lift_w +
                                                        xs[1]]),
                                        static_cast<int>(
                                            lift_texels[static_cast<size_t>(ys[0]) * lift_w +
                                                        xs[0]]));
                                };
                                const __m128i t00 = tap(lx0, ly0), t10 = tap(lx1, ly0);
                                const __m128i t01 = tap(lx0, ly1), t11 = tap(lx1, ly1);
                                const __m128i vff = _mm_set1_epi32(255);
                                __m128 c4[4];
                                for (int ch = 0; ch < 4; ++ch) {
                                    // The count sits in a register because NEON wants an immediate
                                    // for the constant form and ch is a loop variable.
                                    const __m128i sh = _mm_cvtsi32_si128(ch * 8);
                                    const __m128 p00 =
                                        _mm_cvtepi32_ps(_mm_and_si128(_mm_srl_epi32(t00, sh), vff));
                                    const __m128 p10 =
                                        _mm_cvtepi32_ps(_mm_and_si128(_mm_srl_epi32(t10, sh), vff));
                                    const __m128 p01 =
                                        _mm_cvtepi32_ps(_mm_and_si128(_mm_srl_epi32(t01, sh), vff));
                                    const __m128 p11 =
                                        _mm_cvtepi32_ps(_mm_and_si128(_mm_srl_epi32(t11, sh), vff));
                                    const __m128 top =
                                        _mm_add_ps(p00, _mm_mul_ps(_mm_sub_ps(p10, p00), vfu_l));
                                    const __m128 bot =
                                        _mm_add_ps(p01, _mm_mul_ps(_mm_sub_ps(p11, p01), vfu_l));
                                    c4[ch] =
                                        _mm_add_ps(top, _mm_mul_ps(_mm_sub_ps(bot, top), vfv_l));
                                }
                                __m128 m0 = vc0, m1 = vc1, m2 = vc2, m3 = vc3;
                                _MM_TRANSPOSE4_PS(m0, m1, m2, m3);
                                const __m128 mods[4] = {m0, m1, m2, m3};
                                __m128i ci[4];
                                for (int ch = 0; ch < 4; ++ch)
                                    c4[ch] = _mm_min_ps(
                                        _mm_max_ps(_mm_mul_ps(c4[ch], mods[ch]), vzero), v255);
                                const __m128i ai = _mm_cvttps_epi32(c4[3]);
                                if (unit_alpha) {
                                    for (int ch = 0; ch < 3; ++ch)
                                        ci[ch] = _mm_cvttps_epi32(c4[ch]);
                                } else {
                                    const __m128 weight =
                                        _mm_mul_ps(_mm_cvtepi32_ps(ai), _mm_set1_ps(1.f / 128));
                                    for (int ch = 0; ch < 3; ++ch)
                                        ci[ch] = _mm_cvttps_epi32(_mm_mul_ps(c4[ch], weight));
                                }
                                for (int ch = 0; ch < 3; ++ch)
                                    ci[ch] = _mm_min_epi32(ci[ch], vff);
                                const __m128i rgba4 =
                                    _mm_or_si128(_mm_or_si128(ci[0], _mm_slli_epi32(ci[1], 8)),
                                                 _mm_or_si128(_mm_slli_epi32(ci[2], 16),
                                                              _mm_slli_epi32(ai, 24)));
                                alignas(16) uint32_t px4[4];
                                _mm_store_si128(reinterpret_cast<__m128i *>(px4), rgba4);
                                for (int k = 0; k < 4; ++k) {
                                    const int xk = x + k;
                                    const uint32_t fhalf =
                                        (f_hbase + ((xk >> 6) << 12) + f_hoff[xk & 63]) & 0x1fffffu;
                                    vram16[fhalf] = static_cast<uint16_t>(pack_rgba16(px4[k]));
                                    if constexpr (WriteZ)
                                        vram16[dhalf4[k]] = static_cast<uint16_t>(z4[k]);
                                }
                                samples += 16;
                                drawn += 4;
                                continue;
                            }
                        }
                        for (int k = 0; k < 4; ++k) {
                            if (!(pass_mask & (1 << k)))
                                continue;
                            __m128 tex;
                            if (lifted_direct && lifted_axes) {
                                const float fu = lfu[k], fv = lfv[k];
                                const size_t row0 = static_cast<size_t>(ly0[k]) * lift_w;
                                const uint32_t first = lift_texels[row0 + lx0[k]];
                                if (fu == 0 || fv == 0) [[unlikely]] {
                                    const float fraction = fu + fv;
                                    samples += fraction ? 2 : 3;
                                    if (!fraction) {
                                        tex = channels(first);
                                    } else {
                                        const int x1 = fu != 0 ? lx1[k] : lx0[k];
                                        const int y1 = fv != 0 ? ly1[k] : ly0[k];
                                        tex = linear2(
                                            first,
                                            lift_texels[static_cast<size_t>(y1) * lift_w + x1],
                                            fraction);
                                    }
                                } else {
                                    const size_t row1 = static_cast<size_t>(ly1[k]) * lift_w;
                                    samples += 4;
                                    tex = bilinear(first, lift_texels[row0 + lx1[k]],
                                                   lift_texels[row1 + lx0[k]],
                                                   lift_texels[row1 + lx1[k]], fu, fv);
                                }
                            } else if (lifted_direct) {
                                tex = sample_lifted_level(T.tex, T.tex.levels[0], u_4[k], v_4[k],
                                                          samples);
                            } else {
                                tex = sample_linear8_uv(T.tex, palette_f, u_4[k], v_4[k], q_4[k],
                                                        false, samples);
                            }
                            const auto scaled = _mm_mul_ps(tex, vcs[k]);
                            const auto color = _mm_min_ps(_mm_max_ps(scaled, vzero), v255);
                            const int xk = x + k;
                            const uint32_t fhalf =
                                (f_hbase + ((xk >> 6) << 12) + f_hoff[xk & 63]) & 0x1fffffu;
                            write_source_only_half16(vram16, fhalf, color, unit_alpha);
                            if constexpr (WriteZ)
                                vram16[dhalf4[k]] = static_cast<uint16_t>(z4[k]);
                            ++drawn;
                        }
                    }
                }
            }
            for (; x <= x_end; ++x) {
                [[maybe_unused]] uint32_t z = 0;
                [[maybe_unused]] uint32_t dhalf = 0;
                [[maybe_unused]] GsPixelLocation dloc{};
                if constexpr (CheckZ || WriteZ) {
                    z = static_cast<uint32_t>(zf);
                    if constexpr (Depth16)
                        dhalf = (d_hbase + ((x >> 6) << 12) + d_hoff[x & 63]) & 0x1fffffu;
                    else
                        dloc = line.depth.at(x);
                }
                bool pass = true;
                if constexpr (CheckZ) {
                    const uint32_t old_z =
                        Depth16 ? vram16[dhalf] : ((gs_vram[dloc.word] >> dloc.shift) & dloc.mask);
                    if (z < old_z) {
                        ++zfail;
                        pass = false;
                    }
                }
                if (pass) {
                    __m128 tex;
                    if (fast_repeat_level) {
                        const float iq = inverse_q(q);
                        float u = s * iq * w0;
                        float v = t * iq * h0;
                        if (!std::isfinite(u) || !std::isfinite(v)) [[unlikely]] {
                            tex = vzero;
                        } else {
                            u = std::clamp(u, -1073741824.0f, 1073741824.0f);
                            v = std::clamp(v, -1073741824.0f, 1073741824.0f);
                            tex = linear8_repeat_level(T.tex.levels[0], palette_f, u, v, samples);
                        }
                    } else {
                        tex = sample_linear8(T.tex, palette_f, s, t, q, false, samples);
                    }
                    const auto scaled = _mm_mul_ps(tex, vc);
                    const auto color = _mm_min_ps(_mm_max_ps(scaled, vzero), v255);
                    const uint32_t fhalf =
                        (f_hbase + ((x >> 6) << 12) + f_hoff[x & 63]) & 0x1fffffu;
                    write_source_only_half16(vram16, fhalf, color, unit_alpha);
                    if constexpr (WriteZ) {
                        if constexpr (Depth16)
                            vram16[dhalf] = static_cast<uint16_t>(z);
                        else
                            store_pixel(dloc, z);
                    }
                    ++drawn;
                }
                vc = _mm_add_ps(vc, vdc);
                if constexpr (CheckZ || WriteZ)
                    zf += dz;
                s += ds;
                t += dt;
                q += dq;
            }
            g_texture_samples += samples;
            g_ztest_fail += zfail;
            gs_pixels_drawn += drawn;
            g_blended += drawn;
            return;
        }
    }
    const uint32_t d_hbase = line.depth.half_base;
    const uint16_t *DFS_RESTRICT const d_hoff = line.depth.half_offsets;
    for (int x = x_start; x <= x_end; ++x) {
        [[maybe_unused]] uint32_t z = 0;
        [[maybe_unused]] uint32_t dhalf = 0;
        [[maybe_unused]] GsPixelLocation dloc{};
        if constexpr (CheckZ || WriteZ) {
            const double zc = z_in_range ? zf : (zf < 0.0 ? 0.0 : (zf > zmax_d ? zmax_d : zf));
            z = static_cast<uint32_t>(zc);
            if constexpr (Depth16)
                dhalf = (d_hbase + ((x >> 6) << 12) + d_hoff[x & 63]) & 0x1fffffu;
            else
                dloc = line.depth.at(x);
        }
        bool pass = true;
        if constexpr (CheckZ) {
            const uint32_t old_z =
                Depth16 ? vram16[dhalf] : ((gs_vram[dloc.word] >> dloc.shift) & dloc.mask);
            if (z < old_z) {
                ++zfail;
                pass = false;
            }
        }
        if (pass) {
            const auto tex = sample_linear8(T.tex, palette_f, s, t, q, uv, samples);
            const auto scaled = _mm_mul_ps(tex, vc);
            const auto color = _mm_min_ps(_mm_max_ps(scaled, vzero), v255);
            if constexpr (SourceOnly) {
                if (fast_no_dither)
                    write_source_only<Frame16, true>(T, line, x, dither_vec, vram16, color);
                else
                    write_source_only<Frame16, false>(T, line, x, dither_vec, vram16, color);
                if constexpr (WriteZ) {
                    if constexpr (Depth16)
                        vram16[dhalf] = static_cast<uint16_t>(z);
                    else
                        store_pixel(dloc, z);
                }
                ++drawn;
            } else if constexpr (Frame16) {
                if (T.abe) {
                    write_color<true, true>(T, line, x, y, z, color);
                    if constexpr (WriteZ) {
                        if constexpr (Depth16)
                            vram16[dhalf] = static_cast<uint16_t>(z);
                        else
                            store_pixel(dloc, z);
                    }
                    ++drawn;
                } else {
                    write_color<false, true>(T, line, x, y, z, color);
                    if constexpr (WriteZ) {
                        if constexpr (Depth16)
                            vram16[dhalf] = static_cast<uint16_t>(z);
                        else
                            store_pixel(dloc, z);
                    }
                }
            } else {
                write_color<false, true>(T, line, x, y, z, color);
                if constexpr (WriteZ) {
                    if constexpr (Depth16)
                        vram16[dhalf] = static_cast<uint16_t>(z);
                    else
                        store_pixel(dloc, z);
                }
            }
        }
        vc = _mm_add_ps(vc, vdc);
        if constexpr (CheckZ || WriteZ)
            zf += dz;
        s += ds;
        t += dt;
        q += dq;
    }
    g_texture_samples += samples;
    g_ztest_fail += zfail;
    if constexpr (SourceOnly) {
        gs_pixels_drawn += drawn;
        g_blended += drawn;
    } else if constexpr (Frame16) {
        if (T.abe) {
            gs_pixels_drawn += drawn;
            g_blended += drawn;
        }
    }
}

/** Evaluates the edge function of a point against a segment. */
inline double edge(double ax, double ay, double bx, double by, double px, double py) {
    return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

/** Clips a scanline to one edge of a triangle. An exclusive edge needs at least one unit of area in
 * the 1/16 pixel coordinate grid of the GS. */
bool clip_edge(double value, double step, bool inclusive, int &first, int &last) {
    const double limit = inclusive ? 0 : 1.0 / 256;
    if (step > 0)
        first = std::max(first, (int)std::ceil((limit - value) / step));
    else if (step < 0)
        last = std::min(last, (int)std::floor((limit - value) / step));
    else if (value < limit)
        return false;
    return first <= last;
}
} // namespace

/** Rasterizes one triangle with gouraud shading, perspective texture, depth and blend, through the
 * modulated span path when the state allows it. */
void draw_triangle(const Ctx &c, const Vtx &v0, const Vtx &v1, const Vtx &v2, bool gouraud,
                   bool tme, bool abe, bool fge) {
    Target T = make_target(c, tme, abe, fge);
    double area = edge(v0.x, v0.y, v1.x, v1.y, v2.x, v2.y);
    if (area == 0)
        return;
    double minx = std::min({v0.x, v1.x, v2.x}), maxx = std::max({v0.x, v1.x, v2.x});
    double miny = std::min({v0.y, v1.y, v2.y}), maxy = std::max({v0.y, v1.y, v2.y});
    int x0 = std::max((int)std::ceil(minx - 0.5), T.sx0),
        x1 = std::min((int)std::floor(maxx - 0.5), T.sx1);
    int y0 = std::max((int)std::ceil(miny - 0.5), T.sy0),
        y1 = std::min((int)std::floor(maxy - 0.5), T.sy1);
    if (x1 < x0 || y1 < y0)
        return;
    const Vtx *flat = &v2;
    // the sign of the area gives the winding. Edge tests use the same sign.
    double sgn = area > 0 ? 1.0 : -1.0;
    auto topleft = [&](double ax, double ay, double bx, double by) {
        double dx = (bx - ax) * sgn, dy = (by - ay) * sgn;
        return (dy < 0) || (dy == 0 && dx > 0); // bias for the pixels exactly on the edge
    };
    bool tl0 = topleft(v1.x, v1.y, v2.x, v2.y), tl1 = topleft(v2.x, v2.y, v0.x, v0.y),
         tl2 = topleft(v0.x, v0.y, v1.x, v1.y);
    const double sx0 = (v1.y - v2.y) * sgn, sx1 = (v2.y - v0.y) * sgn, sx2 = (v0.y - v1.y) * sgn;
    const double inv_area = 1.0 / std::fabs(area);
    const float db0 = (float)(sx0 * inv_area), db1 = (float)(sx1 * inv_area),
                db2 = (float)(sx2 * inv_area);
    const float dr = gouraud ? (db0 * v0.r + db1 * v1.r + db2 * v2.r) : 0.0f;
    const float dg = gouraud ? (db0 * v0.g + db1 * v1.g + db2 * v2.g) : 0.0f;
    const float db = gouraud ? (db0 * v0.b + db1 * v1.b + db2 * v2.b) : 0.0f;
    const float da = gouraud ? (db0 * v0.a + db1 * v1.a + db2 * v2.a) : 0.0f;
    const double dz = sx0 * inv_area * (double)v0.z + sx1 * inv_area * (double)v1.z +
                      sx2 * inv_area * (double)v2.z;
    const float ds = tme ? (db0 * v0.s + db1 * v1.s + db2 * v2.s) : 0.0f;
    const float dt = tme ? (db0 * v0.t + db1 * v1.t + db2 * v2.t) : 0.0f;
    const float dq = (tme && !v2.uv) ? (db0 * v0.q + db1 * v1.q + db2 * v2.q) : 0.0f;
    const float df = fge ? (db0 * v0.f + db1 * v1.f + db2 * v2.f) : 0.0f;
    const bool linear_mips =
        T.tex.single_filter
            ? T.tex.mag_linear
            : (T.tex.mag_linear && (T.tex.min_filter == 4 || T.tex.min_filter == 5));
    const bool source_only =
        abe && !T.pabe && T.ab_a == 0 && T.ab_b == 2 && T.ab_c == 0 && T.ab_d == 2;
    const bool dst_blend =
        abe && !T.pabe && T.ab_a == 0 && (T.ab_b == 1 || T.ab_b == 2) && T.ab_c == 0 && T.ab_d == 1;
    // A lifted texture reads its linear texels in the same span, repeat and clamp wraps only.
    const bool lifted_span = T.tex.lifted && T.tex.wms <= 1 && T.tex.wmt <= 1;
    const bool modulated = tme && (lifted_span || (!T.tex.lifted && T.tex.psm == PSMT8)) &&
                           linear_mips && T.tex.tfx == 0 && T.tex.tcc && !fge && !T.ate &&
                           !T.date && !T.fbmask && (T.fpsm == PSMCT16 || T.fpsm == PSMCT32) &&
                           (!abe || source_only || dst_blend) &&
                           (!T.zte || T.ztst == 2 || T.ztst == 1);
    const bool check_gequal = T.zte && T.ztst == 2;
    const bool write_z = !T.zmsk;
    const bool frame16 = T.fpsm == PSMCT16;
    const bool depth16 = T.zpsm == PSMZ16 || T.zpsm == PSMZ16S;
    const __m128 vinv128 = _mm_set1_ps(1.f / 128);
    const __m128 vdc = _mm_mul_ps(_mm_set_ps(da, db, dg, dr), vinv128);
    alignas(16) __m128 expanded[256];
    bool palette_alpha128 = false;
    const __m128 *palette =
        modulated && !T.tex.lifted ? sprite_palette_f(T.tex, expanded, &palette_alpha128) : nullptr;
    const bool tri_unit_alpha = palette_alpha128 && !gouraud && flat->a == 128.0f;
    const bool check_gouraud_unit = palette_alpha128 && gouraud;
    for (int y = y0; y <= y1; ++y) {
        const double px = x0 + 0.5, py = y + 0.5;
        double w0 = edge(v1.x, v1.y, v2.x, v2.y, px, py) * sgn;
        double w1 = edge(v2.x, v2.y, v0.x, v0.y, px, py) * sgn;
        double w2 = edge(v0.x, v0.y, v1.x, v1.y, px, py) * sgn;
        int first = 0, last = x1 - x0;
        if (!clip_edge(w0, sx0, tl0, first, last) || !clip_edge(w1, sx1, tl1, first, last) ||
            !clip_edge(w2, sx2, tl2, first, last))
            continue;
        w0 += first * sx0;
        w1 += first * sx1;
        w2 += first * sx2;
        const float b0 = (float)(w0 * inv_area), b1 = (float)(w1 * inv_area),
                    b2 = (float)(w2 * inv_area);
        float r = gouraud ? (b0 * v0.r + b1 * v1.r + b2 * v2.r) : flat->r;
        float g = gouraud ? (b0 * v0.g + b1 * v1.g + b2 * v2.g) : flat->g;
        float b = gouraud ? (b0 * v0.b + b1 * v1.b + b2 * v2.b) : flat->b;
        float a = gouraud ? (b0 * v0.a + b1 * v1.a + b2 * v2.a) : flat->a;
        double zf = (w0 * inv_area) * (double)v0.z + (w1 * inv_area) * (double)v1.z +
                    (w2 * inv_area) * (double)v2.z;
        float s = tme ? (b0 * v0.s + b1 * v1.s + b2 * v2.s) : 0.0f;
        float t = tme ? (b0 * v0.t + b1 * v1.t + b2 * v2.t) : 0.0f;
        float q = (tme && !v2.uv) ? (b0 * v0.q + b1 * v1.q + b2 * v2.q) : 1.0f;
        float f = fge ? (b0 * v0.f + b1 * v1.f + b2 * v2.f) : 0.0f;
        const Scanline line(T, y, !modulated || check_gequal || write_z);
        // GS coordinates are multiples of 1/16, so scanline stepping is exact.
        if (modulated) {
            const __m128 vc = _mm_mul_ps(_mm_set_ps(a, b, g, r), vinv128);
            const int xs = x0 + first, xe = x0 + last;
            bool unit_alpha = tri_unit_alpha;
            if (check_gouraud_unit) {
                const float a_end = a + static_cast<float>(xe - xs) * da;
                unit_alpha = (da >= -3.5e-6f && a >= 128.0f && a_end < 128.95f) ||
                             (da < -3.5e-6f && a < 129.0f && a_end >= 128.05f);
            }
            if (source_only && frame16) {
                if (check_gequal && write_z && depth16) {
                    draw_modulated_span<true, true, true, true, true>(T, line, palette, xs, xe, y,
                                                                      vc, vdc, zf, dz, s, t, q, ds,
                                                                      dt, dq, v2.uv, unit_alpha);
                } else if (check_gequal && write_z) {
                    draw_modulated_span<true, true, true, true, false>(T, line, palette, xs, xe, y,
                                                                       vc, vdc, zf, dz, s, t, q, ds,
                                                                       dt, dq, v2.uv, unit_alpha);
                } else if (check_gequal && depth16) {
                    draw_modulated_span<true, true, true, false, true>(T, line, palette, xs, xe, y,
                                                                       vc, vdc, zf, dz, s, t, q, ds,
                                                                       dt, dq, v2.uv, unit_alpha);
                } else if (check_gequal) {
                    draw_modulated_span<true, true, true, false, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                } else if (write_z && depth16) {
                    draw_modulated_span<true, true, false, true, true>(T, line, palette, xs, xe, y,
                                                                       vc, vdc, zf, dz, s, t, q, ds,
                                                                       dt, dq, v2.uv, unit_alpha);
                } else if (write_z) {
                    draw_modulated_span<true, true, false, true, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                } else {
                    draw_modulated_span<true, true, false, false, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                }
            } else if (source_only) {
                if (check_gequal && write_z) {
                    draw_modulated_span<true, false, true, true, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                } else if (check_gequal) {
                    draw_modulated_span<true, false, true, false, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                } else if (write_z) {
                    draw_modulated_span<true, false, false, true, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                } else {
                    draw_modulated_span<true, false, false, false, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                }
            } else if (frame16) {
                if (check_gequal && write_z && depth16) {
                    draw_modulated_span<false, true, true, true, true>(T, line, palette, xs, xe, y,
                                                                       vc, vdc, zf, dz, s, t, q, ds,
                                                                       dt, dq, v2.uv, unit_alpha);
                } else if (check_gequal && write_z) {
                    draw_modulated_span<false, true, true, true, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                } else if (check_gequal && depth16) {
                    draw_modulated_span<false, true, true, false, true>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                } else if (check_gequal) {
                    draw_modulated_span<false, true, true, false, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                } else if (write_z && depth16) {
                    draw_modulated_span<false, true, false, true, true>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                } else if (write_z) {
                    draw_modulated_span<false, true, false, true, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                } else {
                    draw_modulated_span<false, true, false, false, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                }
            } else {
                if (check_gequal && write_z) {
                    draw_modulated_span<false, false, true, true, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                } else if (check_gequal) {
                    draw_modulated_span<false, false, true, false, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                } else if (write_z) {
                    draw_modulated_span<false, false, false, true, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                } else {
                    draw_modulated_span<false, false, false, false, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                }
            }
        } else {
            for (int x = x0 + first; x <= x0 + last; ++x) {
                uint32_t z = zf < 0 ? 0 : (zf > 4294967295.0 ? 0xFFFFFFFFu : (uint32_t)zf);
                put_vertex_pixel(T, line, x, y, z, r, g, b, a, f, s, t, q, v2.uv);
                r += dr;
                g += dg;
                b += db;
                a += da;
                zf += dz;
                s += ds;
                t += dt;
                q += dq;
                f += df;
            }
        }
    }
}
} // namespace dfs::gs_draw
