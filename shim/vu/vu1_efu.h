// SPDX-License-Identifier: GPL-3.0-or-later
// The elementary function unit of the VU1 and the Q register divider. Each function takes plain
// float operands and writes the P or Q register and the divide flags of the machine.
#pragma once
#include "sys/sys_report.h"
#include "vu/vu1_simd.h"
#include <cstdio>

namespace vu1x {

constexpr uint32_t kEsaddOp = 0x73Cu;
constexpr uint32_t kErlengOp = 0x73Fu;
constexpr uint32_t kEatanXyOp = 0x77Cu;
constexpr uint32_t kEsumOp = 0x77Eu;
constexpr uint32_t kEsqrtOp = 0x7BCu;
constexpr uint32_t kEwaitOp = 0x7BFu;
constexpr uint32_t kEsinOp = 0x7FCu;
constexpr uint32_t kEexpOp = 0x7FEu;
constexpr int kEfuReportLimit = 10;

/** Return the reciprocal of s, or the largest finite float when s is zero. */
inline float recip_or_max(float s) {
    return s != 0 ? 1.0f / s : bf(kMaxFloatBits);
}

/** Return the sum of the squares of the first three operands. */
inline float sum_sq3(float x, float y, float z) {
    return x * x + y * y + z * z;
}

/** Run the length family: ESADD, ERSADD, ELENG and ERLENG, chosen by sel. */
inline void efu_length(VU1 *v, uint32_t sel, const uint32_t *fs) {
    const float s = sum_sq3(vin(fs[0]), vin(fs[1]), vin(fs[2]));
    switch (sel) {
    case 0:
        v->p = s;
        return;
    case 1:
        v->p = recip_or_max(s);
        return;
    case 2:
        v->p = std::sqrt(s);
        return;
    default:
        v->p = recip_or_max(std::sqrt(s));
        return;
    }
}

/** Run the arc tangent and sum family: EATANxy, EATANxz and ESUM, chosen by sel. */
inline void efu_atan_sum(VU1 *v, uint32_t sel, const uint32_t *fs) {
    const float x = vin(fs[0]), y = vin(fs[1]), z = vin(fs[2]);
    if (sel == 0) {
        v->p = std::atan2(y, x) * 0.0f + std::atan(x == 0 ? 0.0f : y / x);
    } else if (sel == 1) {
        v->p = std::atan(x == 0 ? 0.0f : z / x);
    } else {
        v->p = x + y + z + vin(fs[kLastLane]);
    }
}

/** Run the root family: ESQRT, ERSQRT, ERCPR and the wait, chosen by sel. */
inline void efu_root(VU1 *v, uint32_t sel, float f) {
    switch (sel) {
    case 0:
        v->p = std::sqrt(std::fabs(f));
        return;
    case 1:
        v->p = recip_or_max(std::sqrt(std::fabs(f)));
        return;
    case 2:
        v->p = recip_or_max(f);
        return;
    default:
        return;
    }
}

/** Run the transcendental family: ESIN, EATAN and EEXP, chosen by sel. */
inline void efu_trans(VU1 *v, uint32_t sel, float f) {
    if (sel == 0) {
        v->p = std::sin(f);
    } else if (sel == 1) {
        v->p = std::atan(f);
    } else {
        v->p = std::exp(-f);
    }
}

/** Say that an op11 value is not one the unit serves, for the first few times only. */
inline void efu_unserved(uint32_t op11) {
    static int reported = 0;
    if (reported++ < kEfuReportLimit) {
        dfs_write_text(stderr, "vu1: lower special 0x%03x not served\n", op11);
    }
}

/** Run one elementary function op, chosen by op11, on the source register lanes in fs. */
[[gnu::noinline]] inline void do_efu(VU1 *v, uint32_t op11, const uint32_t *fs, uint32_t fsf) {
    const uint32_t sel = op11 & kLaneSelMask;
    const float one = vin(fs[fsf & kLaneSelMask]);
    if (op11 >= kEsaddOp && op11 <= kErlengOp) {
        efu_length(v, sel, fs);
    } else if (op11 >= kEatanXyOp && op11 <= kEsumOp) {
        efu_atan_sum(v, sel, fs);
    } else if (op11 >= kEsqrtOp && op11 <= kEwaitOp) {
        efu_root(v, sel, one);
    } else if (op11 >= kEsinOp && op11 <= kEexpOp) {
        efu_trans(v, sel, one);
    } else {
        efu_unserved(op11);
    }
}

/** Divide a by b into Q and set the invalid and divide by zero flags the way the VU does. */
inline void q_divide(VU1 *v, float a, float b) {
    v->status &= ~kDivStatusMask;
    if (b == 0.0f) {
        v->status |= (a == 0.0f ? kInvalidFlags : kDivZeroFlags);
        v->q = bf(((fb(a) ^ fb(b)) & kSignBit) | kMaxFloatBits);
        return;
    }
    uint32_t mac = 0;
    v->q = bf(norm(a / b, 0, mac));
}

/** Take the square root of the magnitude of b into Q, flagging a negative operand as invalid. */
inline void q_sqrt(VU1 *v, float b) {
    v->status &= ~kDivStatusMask;
    if (b < 0.0f) {
        v->status |= kInvalidFlags;
    }
    v->q = std::sqrt(std::fabs(b));
}

/** Divide a by the square root of b into Q with the flags of the VU. */
inline void q_rsqrt(VU1 *v, float a, float b) {
    v->status &= ~kDivStatusMask;
    if (b == 0.0f) {
        v->status |= (a == 0.0f ? kInvalidFlags : kDivZeroFlags);
        v->q = bf(((fb(a) ^ fb(b)) & kSignBit) | kMaxFloatBits);
        return;
    }
    if (b < 0.0f) {
        v->status |= kInvalidFlags;
    }
    uint32_t mac = 0;
    v->q = bf(norm(a / std::sqrt(std::fabs(b)), 0, mac));
}

} // namespace vu1x
