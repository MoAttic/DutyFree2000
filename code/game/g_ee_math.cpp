// SPDX-License-Identifier: GPL-3.0-or-later
// The guest links the float functions of newlib, which are those of fdlibm: "Copyright (C) 1993 by
// Sun Microsystems, Inc. All rights reserved. Developed at SunPro, a Sun Microsystems, Inc.
// business. Permission to use, copy, modify, and distribute this software is freely granted,
// provided that this notice is preserved." The steps and constants here are theirs, since the order
// of the operations decides the last bit.
#include "g_ee_math.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdlib>

namespace {
/** Bits of values that the functions compare with. */
constexpr uint32_t kOneBits = 0x3f800000, kHalfBits = 0x3f000000, kTinyBits = 0x32000000,
                   kQuarterPiBits = 0x3f490fd8, kThreeQuarterPiBits = 0x4016cbe4,
                   kMediumBits = 0x43490f80, kNotFiniteBits = 0x7f800000;
/** Masks that leave out the low bits of a fraction. */
constexpr uint32_t kTopFractionMask = 0xfffff000, kNearMask = 0xfffffff0, kQuickMask = 0xffffff00;

/** A polynomial in z by its coefficients, from the constant one up. */
template <size_t Count>
constexpr EeFloat polynomial(EeFloat z, const std::array<EeFloat, Count> &terms) {
    EeFloat sum = terms[Count - 1];
    for (size_t i = Count - 1; i > 0; --i) {
        sum = terms[i - 1] + z * sum;
    }
    return sum;
}

/** Scales a value by a power of two. */
constexpr EeFloat scaled(EeFloat x, int power) {
    const int e = ps2fp::exponent(x.bits);
    if (e == 0) {
        return x;
    }
    return EeFloat::raw(ps2fp::detail::pack(x.bits & ps2fp::kSign, e + power, x.bits));
}

// ---- The remainder of an angle by a quarter turn ----

/** An angle less whole quarter turns, in two parts, and the count of the turns. */
struct Reduced {
    EeFloat high, low;
    int turns = 0;
};

/** The same for the angle on the other side of zero. */
constexpr Reduced mirrored(const Reduced &r) {
    return {-r.high, -r.low, -r.turns};
}

/** A quarter turn in three parts, each with what the part leaves over. */
struct QuarterTurn {
    EeFloat part, rest;
};
constexpr std::array<QuarterTurn, 3> kQuarterTurn = {{{1.5707855225e+00f, 1.0804334124e-05f},
                                                      {1.0804273188e-05f, 6.0770999344e-11f},
                                                      {6.0770943833e-11f, 6.1232342629e-17f}}};
constexpr uint32_t kNearQuarterBits = 0x3fc90fd0;

/** Takes one quarter turn from an angle above an eighth of a turn. */
constexpr Reduced reduce_once(EeFloat x) {
    EeFloat z = x - kQuarterTurn[0].part;
    EeFloat rest = kQuarterTurn[0].rest;
    if ((x.bits & kNearMask) == kNearQuarterBits) {
        z -= kQuarterTurn[1].part;
        rest = kQuarterTurn[1].rest;
    }
    const EeFloat high = z - rest;
    return {high, (z - high) - rest, 1};
}

/** The first multiples of a quarter turn, cut to the bits that the quick check compares. */
constexpr std::array<float, 32> kQuarterMultiples = {
    1.57077026e+00f, 3.14154053e+00f, 4.71228027e+00f, 6.28308105e+00f, 7.85388184e+00f,
    9.42456055e+00f, 1.09953613e+01f, 1.25661621e+01f, 1.41369629e+01f, 1.57077637e+01f,
    1.72783203e+01f, 1.88491211e+01f, 2.04199219e+01f, 2.19907227e+01f, 2.35615234e+01f,
    2.51323242e+01f, 2.67031250e+01f, 2.82739258e+01f, 2.98447266e+01f, 3.14155273e+01f,
    3.29863281e+01f, 3.45566406e+01f, 3.61279297e+01f, 3.76982422e+01f, 3.92695312e+01f,
    4.08398438e+01f, 4.24111328e+01f, 4.39814453e+01f, 4.55527344e+01f, 4.71230469e+01f,
    4.86943359e+01f, 5.02646484e+01f};
constexpr EeFloat kTurnsPerRadian = 6.3661980629e-01f;
/** How many bits the first and the second part may cancel before the next part is needed. */
constexpr std::array<int, 2> kCancelledBits = {8, 25};

/** Takes the whole quarter turns from an angle of up to 128 of them. */
constexpr Reduced reduce_medium(EeFloat x) {
    const int turns = (x * kTurnsPerRadian + EeFloat(0.5f)).whole();
    const EeFloat count = EeFloat::of(turns);
    EeFloat rest = x - count * kQuarterTurn[0].part;
    EeFloat tail = count * kQuarterTurn[0].rest;
    EeFloat high = rest - tail;
    const auto known = static_cast<size_t>(turns);
    const bool clear = known < kQuarterMultiples.size() &&
                       (x.bits & kQuickMask) != EeFloat(kQuarterMultiples.at(known - 1)).bits;
    for (size_t i = 0; !clear && i < kCancelledBits.size(); ++i) {
        if (ps2fp::exponent(x.bits) - ps2fp::exponent(high.bits) <= kCancelledBits[i]) {
            break;
        }
        const EeFloat before = rest;
        const EeFloat taken = count * kQuarterTurn[i + 1].part;
        rest = before - taken;
        tail = count * kQuarterTurn[i + 1].rest - ((before - rest) - taken);
        high = rest - tail;
    }
    return {high, (rest - high) - tail, turns};
}

/** The bits of 2 / pi, eight to an entry. */
constexpr uint8_t kTwoOverPi[] = {
    0xA2, 0xF9, 0x83, 0x6E, 0x4E, 0x44, 0x15, 0x29, 0xFC, 0x27, 0x57, 0xD1, 0xF5, 0x34, 0xDD, 0xC0,
    0xDB, 0x62, 0x95, 0x99, 0x3C, 0x43, 0x90, 0x41, 0xFE, 0x51, 0x63, 0xAB, 0xDE, 0xBB, 0xC5, 0x61,
    0xB7, 0x24, 0x6E, 0x3A, 0x42, 0x4D, 0xD2, 0xE0, 0x06, 0x49, 0x2E, 0xEA, 0x09, 0xD1, 0x92, 0x1C,
    0xFE, 0x1D, 0xEB, 0x1C, 0xB1, 0x29, 0xA7, 0x3E, 0xE8, 0x82, 0x35, 0xF5, 0x2E, 0xBB, 0x44, 0x84,
    0xE9, 0x9C, 0x70, 0x26, 0xB4, 0x5F, 0x7E, 0x41, 0x39, 0x91, 0xD6, 0x39, 0x83, 0x53, 0x39, 0xF4,
    0x9C, 0x84, 0x5F, 0x8B, 0xBD, 0xF9, 0x28, 0x3B, 0x1F, 0xF8, 0x97, 0xFF, 0xDE, 0x05, 0x98, 0x0F,
    0xEF, 0x2F, 0x11, 0x8B, 0x5A, 0x0A, 0x6D, 0x1F, 0x6D, 0x36, 0x7E, 0xCF, 0x27, 0xCB, 0x09, 0xB7,
    0x4F, 0x46, 0x3F, 0x66, 0x9E, 0x5F, 0xEA, 0x2D, 0x75, 0x27, 0xBA, 0xC7, 0xEB, 0xE5, 0xF1, 0x7B,
    0x3D, 0x07, 0x39, 0xF7, 0x8A, 0x52, 0x92, 0xEA, 0x6B, 0xFB, 0x5F, 0xB1, 0x1F, 0x8D, 0x5D, 0x08,
    0x56, 0x03, 0x30, 0x46, 0xFC, 0x7B, 0x6B, 0xAB, 0xF0, 0xCF, 0xBC, 0x20, 0x9A, 0xF4, 0x36, 0x1D,
    0xA9, 0xE3, 0x91, 0x61, 0x5E, 0xE6, 0x1B, 0x08, 0x65, 0x99, 0x85, 0x5F, 0x14, 0xA0, 0x68, 0x40,
    0x8D, 0xFF, 0xD8, 0x80, 0x4D, 0x73, 0x27, 0x31, 0x06, 0x06, 0x15, 0x56, 0xCA, 0x73, 0xA8, 0xC9,
    0x60, 0xE2, 0x7B, 0xC0, 0x8C, 0x6B};

/** The entry of 2 / pi at an index. */
EeFloat two_over_pi(int at) {
    const auto index = static_cast<size_t>(at);
    if (index >= std::size(kTwoOverPi)) {
        std::abort();
    }
    return EeFloat::of(kTwoOverPi[index]);
}

/** A quarter turn in pieces of eight bits. */
constexpr EeFloat kQuarterPieces[] = {1.5703125000e+00f, 4.5776367188e-04f, 2.5987625122e-05f,
                                      7.5437128544e-08f, 6.0026650317e-11f, 7.3896444519e-13f,
                                      5.3845816694e-15f, 5.6378512969e-18f, 8.3009228831e-20f,
                                      3.2756352257e-22f, 6.3331015649e-25f};

constexpr int kDigitBits = 8, kDigitBase = 256, kDigitMax = 255, kOctants = 8;
/** The product keeps this many bits before the point, which count eight quarter turns. */
constexpr int kTurnBits = 3;
constexpr EeFloat kTurnsKept = 8.0f, kPerTurnsKept = 0.125f;
constexpr EeFloat kBase = 256.0f, kPerBase = 3.90625e-03f;
/** The digits that the product starts with after the first, and the room for more. */
constexpr int kFirstDigits = 9, kMostDigits = 20, kAngleParts = 3;
/** The exponent that leaves the first eight bits of an angle before the point. */
constexpr int kAngleExponent = ps2fp::kBias + 7;

/** The reduction of Payne and Hanek: multiplies the angle by the bits of 2 / pi that matter and
 *  keeps the part of the product that is less than eight quarter turns. */
class LargeAngle {
  public:
    explicit LargeAngle(EeFloat x) {
        const int exponent = ps2fp::exponent(x.bits) - kAngleExponent;
        EeFloat z = scaled(x, -exponent);
        for (int i = 0; i + 1 < kAngleParts; ++i) {
            angle_[i] = EeFloat::of(z.whole());
            z = (z - angle_[i]) * kBase;
        }
        last_ = kAngleParts - 1;
        angle_[last_] = z;
        while (last_ > 0 && angle_[last_] == EeFloat(0.0f)) {
            --last_;
        }
        skipped_ = std::max((exponent - kTurnBits) / kDigitBits, 0);
        power_ = exponent - kDigitBits * (skipped_ + 1);
    }

    Reduced reduce() {
        for (int i = 0; i <= kFirstDigits; ++i) {
            product_[i] = product_digit(i);
        }
        split();
        while (fraction_ == EeFloat(0.0f) && cancelled()) {
            extend();
            split();
        }
        normalize();
        return sum();
    }

  private:
    /** One digit of the angle times 2 / pi. */
    EeFloat product_digit(int i) const {
        EeFloat sum = 0.0f;
        for (int j = 0; j <= last_; ++j) {
            const int at = skipped_ + i - j;
            sum += angle_[j] * (at < 0 ? EeFloat(0.0f) : two_over_pi(at));
        }
        return sum;
    }

    /** The last digit in use. */
    int &top_digit() {
        if (count_ < 1 || count_ > kMostDigits) {
            std::abort();
        }
        return digits_[count_ - 1];
    }

    /** Splits the product into the count of quarter turns, the digits after it and the fraction. */
    void split() {
        EeFloat z = product_[count_];
        for (int i = 0, j = count_; j > 0; ++i, --j) {
            const EeFloat carry = EeFloat::of((z * kPerBase).whole());
            digits_[i] = (z - kBase * carry).whole();
            z = product_[j - 1] + carry;
        }
        z = scaled(z, power_);
        z -= kTurnsKept * ee_floor(z * kPerTurnsKept);
        turns_ = z.whole();
        fraction_ = z - EeFloat::of(turns_);
        above_half_ = 0;
        int &top = top_digit();
        if (power_ > 0) {
            const int whole = top >> (kDigitBits - power_);
            turns_ += whole;
            top -= whole << (kDigitBits - power_);
            above_half_ = top >> (kDigitBits - 1 - power_);
        } else if (power_ == 0) {
            above_half_ = top >> kDigitBits;
        } else if (fraction_ >= EeFloat(0.5f)) {
            above_half_ = 2;
        }
        if (above_half_ > 0) {
            ++turns_;
            complement();
        }
    }

    /** Turns a fraction above one half into what it lacks to one. */
    void complement() {
        bool carry = false;
        for (int i = 0; i < count_; ++i) {
            if (carry) {
                digits_[i] = kDigitMax - digits_[i];
            } else if (digits_[i] != 0) {
                carry = true;
                digits_[i] = kDigitBase - digits_[i];
            }
        }
        if (power_ > 0) {
            top_digit() &= kDigitMax >> power_;
        }
        if (above_half_ == 2) {
            fraction_ = EeFloat(1.0f) - fraction_;
            if (carry) {
                fraction_ -= scaled(1.0f, power_);
            }
        }
    }

    /** Tells whether the digits after the first ones are all zero, so more of 2 / pi is needed. */
    bool cancelled() const {
        return std::all_of(digits_ + kFirstDigits, digits_ + std::max(count_, kFirstDigits),
                           [](int digit) { return digit == 0; });
    }

    /** Takes as many more digits of 2 / pi as the last ones that came out zero. */
    void extend() {
        int more = 1;
        while (digits_[kFirstDigits - more] == 0) {
            ++more;
        }
        for (int i = count_ + 1; i <= count_ + more; ++i) {
            product_[i] = product_digit(i);
        }
        count_ += more;
    }

    /** Ends the digits with one that is not zero, the fraction among them. */
    void normalize() {
        if (fraction_ == EeFloat(0.0f)) {
            do {
                --count_;
                power_ -= kDigitBits;
            } while (digits_[count_] == 0);
            return;
        }
        const EeFloat z = scaled(fraction_, -power_);
        if (z >= kBase) {
            const EeFloat carry = EeFloat::of((z * kPerBase).whole());
            digits_[count_++] = (z - kBase * carry).whole();
            power_ += kDigitBits;
            digits_[count_] = carry.whole();
        } else {
            digits_[count_] = z.whole();
        }
    }

    /** Multiplies the digits by a quarter turn and adds them up, the smallest first. */
    Reduced sum() {
        EeFloat weight = scaled(1.0f, power_);
        for (int i = count_; i >= 0; --i) {
            product_[i] = weight * EeFloat::of(digits_[i]);
            weight *= kPerBase;
        }
        EeFloat parts[kMostDigits];
        for (int i = count_; i >= 0; --i) {
            EeFloat part = 0.0f;
            for (int k = 0; k <= kFirstDigits && k <= count_ - i; ++k) {
                part += kQuarterPieces[k] * product_[i + k];
            }
            parts[count_ - i] = part;
        }
        EeFloat high = 0.0f;
        for (int i = count_; i >= 0; --i) {
            high += parts[i];
        }
        EeFloat low = parts[0] - high;
        for (int i = 1; i <= count_; ++i) {
            low += parts[i];
        }
        const int turns = turns_ % kOctants;
        return above_half_ ? Reduced{-high, -low, turns} : Reduced{high, low, turns};
    }

    EeFloat angle_[kAngleParts], product_[kMostDigits];
    int digits_[kMostDigits] = {};
    EeFloat fraction_;
    int last_ = 0, skipped_ = 0, power_ = 0, count_ = kFirstDigits, turns_ = 0, above_half_ = 0;
};

/** Takes the whole quarter turns from an angle above an eighth of a turn. */
Reduced reduce(EeFloat x) {
    const EeFloat size = x.absolute();
    Reduced r;
    if (size.bits < kThreeQuarterPiBits) {
        r = reduce_once(size);
    } else if (size.bits <= kMediumBits) {
        r = reduce_medium(size);
    } else {
        r = LargeAngle(size).reduce();
    }
    return x.negative() ? mirrored(r) : r;
}

// ---- The sine and the cosine of an eighth of a turn ----

constexpr EeFloat kSineFirst = -1.6666667163e-01f;
constexpr std::array<EeFloat, 5> kSineTerms = {8.3333337680e-03f, -1.9841270114e-04f,
                                               2.7557314297e-06f, -2.5050759689e-08f,
                                               1.5896910177e-10f};
constexpr std::array<EeFloat, 6> kCosineTerms = {4.1666667908e-02f, -1.3888889225e-03f,
                                                 2.4801587642e-05f, -2.7557314297e-07f,
                                                 2.0875723372e-09f, -1.1359647598e-11f};
/** Above these angles the cosine is taken from a constant that is close to it. */
constexpr uint32_t kCosineSmallBits = 0x3e99999a, kCosineLargeBits = 0x3f480000,
                   kQuarterStep = 0x01000000;
constexpr EeFloat kCosineLargeBase = 0.28125f;

/** The sine of an angle that has no second part. */
EeFloat kernel_sin(EeFloat x) {
    if (x.magnitude() < kTinyBits) {
        return x;
    }
    const EeFloat z = x * x;
    const EeFloat cube = z * x;
    return x + cube * (kSineFirst + z * polynomial(z, kSineTerms));
}

/** The sine of a reduced angle. */
EeFloat kernel_sin(const Reduced &angle) {
    const EeFloat x = angle.high, y = angle.low;
    if (x.magnitude() < kTinyBits) {
        return x;
    }
    const EeFloat z = x * x;
    const EeFloat cube = z * x;
    const EeFloat r = polynomial(z, kSineTerms);
    return x - ((z * (EeFloat(0.5f) * y - cube * r) - y) - cube * kSineFirst);
}

/** The cosine of a reduced angle. */
EeFloat kernel_cos(const Reduced &angle) {
    const EeFloat x = angle.high, y = angle.low, one = 1.0f, half = 0.5f;
    const uint32_t size = x.magnitude();
    if (size < kTinyBits) {
        return one;
    }
    const EeFloat z = x * x;
    const EeFloat r = z * polynomial(z, kCosineTerms);
    if (size < kCosineSmallBits) {
        return one - (half * z - (z * r - x * y));
    }
    const EeFloat base =
        size > kCosineLargeBits ? kCosineLargeBase : EeFloat::raw(size - kQuarterStep);
    const EeFloat rest = half * z - base;
    return (one - base) - (rest - (z * r - x * y));
}

/** The sine, or the cosine as the sine of an angle one quarter turn on. */
EeFloat turned(const Reduced &angle, int quarter) {
    constexpr uint32_t kQuarterMask = 3;
    const auto at = static_cast<uint32_t>(angle.turns + quarter) & kQuarterMask;
    const EeFloat value = (at & 1) ? kernel_cos(angle) : kernel_sin(angle);
    return (at & 2) ? -value : value;
}

// ---- The arc functions ----

constexpr EeFloat kPi = 3.1415925026e+00f, kHalfPiHigh = 1.5707962513e+00f,
                  kHalfPiLow = 7.5497894159e-08f, kQuarterPiHigh = 7.8539818525e-01f;
constexpr std::array<EeFloat, 6> kArcTop = {1.6666667163e-01f, -3.2556581497e-01f,
                                            2.0121252537e-01f, -4.0055535734e-02f,
                                            7.9153501429e-04f, 3.4793309169e-05f};
constexpr std::array<EeFloat, 5> kArcBottom = {1.0000000000e+00f, -2.4033949375e+00f,
                                               2.0209457874e+00f, -6.8828397989e-01f,
                                               7.7038154006e-02f};
constexpr uint32_t kArcNearOneBits = 0x3F79999A, kArcTinyBits = 0x23000000;

/** The ratio that corrects an arc near zero, by the square of its sine. */
EeFloat arc_ratio(EeFloat z) {
    return (z * polynomial(z, kArcTop)) / polynomial(z, kArcBottom);
}

/** A root with its low bits cut, and what the cut took from it. */
struct CutRoot {
    EeFloat high, rest;
};
/** Cuts the root of a square. */
CutRoot cut_root(EeFloat square, EeFloat root) {
    const EeFloat high = EeFloat::raw(root.bits & kTopFractionMask);
    return {high, (square - high * high) / (root + high)};
}
} // namespace

EeFloat ee_floor(EeFloat x) {
    const int e = ps2fp::exponent(x.bits) - ps2fp::kBias;
    if (e >= ps2fp::kFractionBits) {
        return x;
    }
    if (e < 0) {
        return x.negative() && x.magnitude() ? EeFloat(-1.0f) : EeFloat(0.0f);
    }
    const uint32_t below = ps2fp::kFraction >> e;
    if (!(x.bits & below)) {
        return x;
    }
    const uint32_t up = x.negative() ? ps2fp::kHidden >> e : 0;
    return EeFloat::raw((x.bits + up) & ~below);
}

EeFloat ee_sqrt(EeFloat x) {
    return std::sqrt(x.host());
}

EeFloat ee_sin(EeFloat x) {
    if (x.magnitude() <= kQuarterPiBits) {
        return kernel_sin(x);
    }
    return x.magnitude() >= kNotFiniteBits ? x - x : turned(reduce(x), 0);
}

EeFloat ee_cos(EeFloat x) {
    if (x.magnitude() <= kQuarterPiBits) {
        return kernel_cos({x, 0.0f});
    }
    return x.magnitude() >= kNotFiniteBits ? x - x : turned(reduce(x), 1);
}

EeFloat ee_acos(EeFloat x) {
    const uint32_t size = x.magnitude();
    const EeFloat one = 1.0f, half = 0.5f, two = 2.0f;
    if (size >= kOneBits) {
        return size == kOneBits && x.negative() ? kPi + two * kHalfPiLow : EeFloat(0.0f);
    }
    if (size <= kArcTinyBits) {
        return kHalfPiHigh + kHalfPiLow;
    }
    if (size < kHalfBits) {
        return kHalfPiHigh - (x - (kHalfPiLow - x * arc_ratio(x * x)));
    }
    const EeFloat z = (x.negative() ? one + x : one - x) * half;
    const EeFloat root = ee_sqrt(z);
    if (x.negative()) {
        return kPi - two * (root + (arc_ratio(z) * root - kHalfPiLow));
    }
    const CutRoot cut = cut_root(z, root);
    return two * (cut.high + (arc_ratio(z) * root + cut.rest));
}

EeFloat ee_asin(EeFloat x) {
    const uint32_t size = x.magnitude();
    const EeFloat two = 2.0f;
    if (size >= kOneBits) {
        return size == kOneBits ? x * kHalfPiHigh + x * kHalfPiLow : EeFloat(0.0f);
    }
    if (size < kHalfBits) {
        return size < kTinyBits ? x : x + x * arc_ratio(x * x);
    }
    const EeFloat t = (EeFloat(1.0f) - x.absolute()) * EeFloat(0.5f);
    const EeFloat ratio = arc_ratio(t);
    const EeFloat root = ee_sqrt(t);
    EeFloat arc;
    if (size >= kArcNearOneBits) {
        arc = kHalfPiHigh - (two * (root + root * ratio) - kHalfPiLow);
    } else {
        const CutRoot cut = cut_root(t, root);
        const EeFloat p = two * root * ratio - (kHalfPiLow - two * cut.rest);
        arc = kQuarterPiHigh - (p - (kQuarterPiHigh - two * cut.high));
    }
    return x.negative() ? -arc : arc;
}
