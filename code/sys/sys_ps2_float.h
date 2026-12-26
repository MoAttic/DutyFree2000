// SPDX-License-Identifier: GPL-3.0-or-later
// The scalar float unit of the PS2 that the EE COP1 and the VU0 macro mode share. It lives in
// code/sys so that the game code and the shim may both use it. Every value is a register word. A
// denormal operand reads as a signed zero, there is no infinity or NaN (the largest finite value
// stands for them), results are chopped, the adder drops the bits that the smaller operand loses in
// alignment, and the multiplier is one unit low for some operands. The multiplier, divider and
// square root follow PS2Float.cpp of the PCSX2 project (GPL-3.0+, pull request 12001, Copyright
// 2002-2024 PCSX2 Dev Team).
#pragma once
#include <array>
#include <bit>
#include <cstdint>

namespace ps2fp {

constexpr uint32_t kSign = 0x80000000u;
constexpr uint32_t kMagnitude = 0x7FFFFFFFu;
constexpr uint32_t kMax = 0x7F7FFFFFu;
constexpr uint32_t kFraction = 0x007FFFFFu;
constexpr uint32_t kHidden = 0x00800000u;
constexpr int kFractionBits = 23;
constexpr int kBias = 127;
constexpr int kExponentAll = 255;
/** An operand this many binades below the other adds nothing. */
constexpr int kLostBinades = 25;

/** The biased exponent of a word. */
constexpr int exponent(uint32_t a) {
    return static_cast<int>((a >> kFractionBits) & kExponentAll);
}

/** A word as the unit reads it as an operand: denormals are zero and the top binade is clamped. */
constexpr uint32_t operand(uint32_t a) {
    const int e = exponent(a);
    if (e == 0) {
        return a & kSign;
    }
    return e == kExponentAll ? (a & kSign) | kMax : a;
}

namespace detail {

/** Packs a result, clamping an overflow and flushing an underflow. */
constexpr uint32_t pack(uint32_t sign, int e, uint32_t mantissa) {
    if (e >= kExponentAll) {
        return sign | kMax;
    }
    return e < 1 ? sign
                 : sign | (static_cast<uint32_t>(e) << kFractionBits) | (mantissa & kFraction);
}

// The layout of the double that carries an exact result.
constexpr int kWordBits = 32;
constexpr int kDoubleFractionBits = 52;
constexpr uint64_t kDoubleExponentMask = 0x7FF;
constexpr int kDoubleBias = 1023;

/** Chops an exact result that a double holds to a register word. */
constexpr uint32_t chop(double r) {
    const uint64_t bits = std::bit_cast<uint64_t>(r);
    const uint32_t sign = static_cast<uint32_t>(bits >> kWordBits) & kSign;
    const int e =
        static_cast<int>((bits >> kDoubleFractionBits) & kDoubleExponentMask) - kDoubleBias + kBias;
    return pack(sign, e, static_cast<uint32_t>(bits >> (kDoubleFractionBits - kFractionBits)));
}

/** The value of an operand word. */
constexpr double value(uint32_t a) {
    return static_cast<double>(std::bit_cast<float>(a));
}

/** A partial product, with the bit that completes its two's complement when it is negative. */
struct BoothTerm {
    uint32_t data;
    uint32_t negate;
};

/** The two words a carry save adder leaves. */
struct Carried {
    uint32_t lo;
    uint32_t hi;
};

// The three bit windows of a radix 4 Booth digit: which double a, which negate it, and the last
// that is not zero.
constexpr uint32_t kBoothWindowMask = 7u;
constexpr uint32_t kBoothPlusTwoWindow = 3;
constexpr uint32_t kBoothMinusTwoWindow = 4;
constexpr uint32_t kBoothLastNonzeroWindow = 6;
/** The partial products of a 24 bit multiplier. */
constexpr uint32_t kBoothTermCount = 8;

/** One radix 4 Booth partial product of a by the digit of b at position bit. */
constexpr BoothTerm booth(uint32_t a, uint32_t b, uint32_t bit) {
    const uint32_t test = (bit ? b >> (bit * 2 - 1) : b << 1) & kBoothWindowMask;
    a <<= (bit * 2);
    a += (test == kBoothPlusTwoWindow || test == kBoothMinusTwoWindow) ? a : 0u;
    const uint32_t neg =
        (test >= kBoothMinusTwoWindow && test <= kBoothLastNonzeroWindow) ? ~0u : 0u;
    const uint32_t pos = 1u << (bit * 2);
    a ^= (neg & (0u - pos));
    a &= (test >= 1 && test <= kBoothLastNonzeroWindow) ? ~0u : 0u;
    return {a, neg & pos};
}

/** A carry save adder. */
constexpr Carried add3(uint32_t a, uint32_t b, uint32_t c) {
    const uint32_t u = a ^ b;
    return {u ^ c, ((u & c) | (a & b)) << 1};
}

// The bits of the tree that the hardware leaves out of the fifth and sixth partial products, the
// two of the sixth that it adds back later, the low bits it drops before the last sum and the one
// bit of the product that the sum can change.
constexpr uint32_t kFifthTermSkippedMask = 0x7FFu;
constexpr uint32_t kSixthTermSkippedMask = 0xFFFu;
constexpr uint32_t kSixthTermHighBit = 0x800u;
constexpr uint32_t kSixthTermLowBit = 0x400u;
constexpr uint32_t kDroppedSumMask = 0x7FFFu;
constexpr uint32_t kProductErrorBit = 0x8000u;

/** Every partial product of a by b, from the lowest digit up. */
constexpr std::array<BoothTerm, kBoothTermCount> booth_terms(uint32_t a, uint32_t b) {
    std::array<BoothTerm, kBoothTermCount> terms{};
    for (uint32_t i = 0; i < kBoothTermCount; ++i) {
        terms[i] = booth(a, b, i);
    }
    return terms;
}

/** The product of two 24 bit mantissas as the hardware tree sums it: some low bits are never added,
 * which can take one from bit 15 of the exact product. */
constexpr uint64_t mul_mantissa(uint32_t a, uint32_t b) {
    const uint64_t full = static_cast<uint64_t>(a) * static_cast<uint64_t>(b);
    auto [b0, b1, b2, b3, b4, b5, b6, b7] = booth_terms(a, b);
    const Carried t0 = add3(b1.data, b2.data, b3.data);
    Carried t1 = add3(b4.data & ~kFifthTermSkippedMask, b5.data & ~kSixthTermSkippedMask, b6.data);
    t1.hi |= b6.negate | (b5.data & kSixthTermHighBit);
    b7.data |= (b5.data & kSixthTermLowBit) + b5.negate;
    const Carried t2 = add3(b0.data, t0.lo, t0.hi);
    const Carried t3 = add3(b7.data, t1.lo, t1.hi);
    const Carried t4 = add3(t2.hi, t3.lo, t3.hi);
    Carried t5 = add3(t2.lo, t4.lo, t4.hi);
    t5.hi += b7.negate;
    t5.lo &= ~kDroppedSumMask;
    t5.hi &= ~kDroppedSumMask;
    const uint32_t low = t5.lo + t5.hi;
    return full - ((low ^ full) & kProductErrorBit);
}

/** The bits below the binary point of the redundant remainder. */
constexpr int kRemainderPointBits = 24;

/** The digit the divider and the root pick from their redundant remainder: one from a quarter up,
 * minus one below minus a half. */
constexpr int quotient_digit(uint32_t sum, uint32_t carry) {
    constexpr uint32_t low = (1u << kRemainderPointBits) - 1;
    const int32_t test = static_cast<int32_t>(((sum & ~low) + carry) | (sum & low));
    if (test >= static_cast<int32_t>(kHidden)) {
        return 1;
    }
    return test < static_cast<int32_t>(~0u << kRemainderPointBits) ? -1 : 0;
}

/** The remainder of the digit recurrence in carry save form. */
struct Remainder {
    uint32_t sum;
    uint32_t carry;
    /** Adds or takes away the term the last digit calls for and returns the next digit. */
    constexpr int step(int digit, uint32_t term) {
        const uint32_t taken = digit < 0 ? term : 0u;
        const uint32_t add = digit > 0 ? ~term : taken;
        const uint32_t in = carry + (digit > 0 ? 1u : 0u);
        const uint32_t u = sum ^ in;
        const uint32_t next_carry = ((sum & in) | (u & add)) << 1;
        const uint32_t next_sum = u ^ add;
        const int next = digit ? quotient_digit(next_sum, next_carry) : quotient_digit(sum, in);
        sum = next_sum << 1;
        carry = next_carry << 1;
        return next;
    }
};

constexpr int kDigits = 25;

/** A word as a signed integer that orders the way the float values do, both zeros equal. */
constexpr int32_t order(uint32_t a) {
    const auto magnitude = static_cast<int32_t>(a & kMagnitude);
    return (a & kSign) ? -magnitude : magnitude;
}

} // namespace detail

/** a + b. */
constexpr uint32_t add(uint32_t a, uint32_t b) {
    a = operand(a);
    b = operand(b);
    const int ea = exponent(a), eb = exponent(b);
    if (!ea || !eb) {
        if (ea) {
            return a;
        }
        return eb ? b : a & b;
    }
    const int diff = ea - eb;
    if (diff >= kLostBinades) {
        return a;
    }
    if (diff <= -kLostBinades) {
        return b;
    }
    if (diff > 0) {
        b &= ~0u << (diff - 1);
    } else if (diff < 0) {
        a &= ~0u << (-diff - 1);
    }
    const double sum = detail::value(a) + detail::value(b);
    return sum == 0.0 ? 0u : detail::chop(sum);
}

/** a - b. */
constexpr uint32_t sub(uint32_t a, uint32_t b) {
    return add(a, b ^ kSign);
}

/** a * b. The operands do not commute: b is the one the multiplier recodes. */
constexpr uint32_t mul(uint32_t a, uint32_t b) {
    a = operand(a);
    b = operand(b);
    const uint32_t sign = (a ^ b) & kSign;
    if (!exponent(a) || !exponent(b)) {
        return sign;
    }
    int e = exponent(a) + exponent(b) - kBias;
    auto m = static_cast<uint32_t>(
        detail::mul_mantissa((a & kFraction) | kHidden, (b & kFraction) | kHidden) >>
        kFractionBits);
    if (m > (kHidden | kFraction)) {
        m >>= 1;
        ++e;
    }
    return detail::pack(sign, e, m);
}

/** acc + a * b. */
constexpr uint32_t madd(uint32_t acc, uint32_t a, uint32_t b) {
    return add(acc, mul(a, b));
}

/** acc - a * b. */
constexpr uint32_t msub(uint32_t acc, uint32_t a, uint32_t b) {
    return sub(acc, mul(a, b));
}

/** a / b. A zero divisor gives the largest value with the sign of the quotient. */
constexpr uint32_t div(uint32_t a, uint32_t b) {
    a = operand(a);
    b = operand(b);
    const uint32_t sign = (a ^ b) & kSign;
    if (!exponent(b)) {
        return sign | kMax;
    }
    if (!exponent(a)) {
        return sign;
    }
    const uint32_t divisor = ((b & kFraction) | kHidden) << 2;
    detail::Remainder rest{((a & kFraction) | kHidden) << 2, 0};
    uint32_t quotient = 0;
    int digit = 1;
    for (int i = 0; i < detail::kDigits; ++i) {
        quotient = (quotient << 1) + static_cast<uint32_t>(digit);
        digit = rest.step(digit, divisor);
    }
    int e = exponent(a) - exponent(b) + kBias - 1;
    if (quotient > (kHidden | kFraction)) {
        ++e;
        quotient >>= 1;
    }
    return detail::pack(sign, e, quotient);
}

/** The square root of the magnitude of a. */
constexpr uint32_t sqrt(uint32_t a) {
    a = operand(a);
    if (!exponent(a)) {
        return 0;
    }
    uint32_t radicand = ((a & kFraction) | kHidden) << 1;
    if (!(a & kHidden)) {
        radicand <<= 1;
    }
    detail::Remainder rest{radicand, 0};
    uint32_t root = 0;
    int digit = 1;
    for (int i = 0; i < detail::kDigits; ++i) {
        const uint32_t term = root + (static_cast<uint32_t>(digit) << (detail::kDigits - 1 - i));
        root += static_cast<uint32_t>(digit) << (detail::kDigits - i);
        digit = rest.step(digit, term);
    }
    return detail::pack(0, (exponent(a) + kBias) >> 1, root >> 2);
}

/** a / sqrt(|b|). */
constexpr uint32_t rsqrt(uint32_t a, uint32_t b) {
    return div(a, sqrt(b));
}

/** A fixed point integer with the given count of fraction bits as a float. */
constexpr uint32_t itof(uint32_t a, int fraction) {
    const auto v = static_cast<int32_t>(a);
    return v ? detail::chop(static_cast<double>(v) / static_cast<double>(1 << fraction)) : 0u;
}

/** A float as a fixed point integer, chopped and saturated. */
constexpr uint32_t ftoi(uint32_t a, int fraction) {
    constexpr double limit = 2147483648.0;
    const double v = detail::value(operand(a)) * static_cast<double>(1 << fraction);
    if (v >= limit) {
        return kMagnitude;
    }
    return v <= -limit ? kSign : static_cast<uint32_t>(static_cast<int32_t>(v));
}

/** a == b. Both zeros and every denormal are equal. */
constexpr bool equal(uint32_t a, uint32_t b) {
    return detail::order(operand(a)) == detail::order(operand(b));
}

/** a < b. */
constexpr bool less(uint32_t a, uint32_t b) {
    return detail::order(operand(a)) < detail::order(operand(b));
}

/** The larger of two words, ordered as sign and magnitude. The word passes through unchanged. */
constexpr uint32_t max(uint32_t a, uint32_t b) {
    const bool first = static_cast<int32_t>(a) > static_cast<int32_t>(b);
    return first != static_cast<bool>(a & b & kSign) ? a : b;
}

/** The smaller of two words, ordered as sign and magnitude. The word passes through unchanged. */
constexpr uint32_t min(uint32_t a, uint32_t b) {
    const bool first = static_cast<int32_t>(a) < static_cast<int32_t>(b);
    return first != static_cast<bool>(a & b & kSign) ? a : b;
}

} // namespace ps2fp
