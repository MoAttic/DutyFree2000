// SPDX-License-Identifier: GPL-3.0-or-later
// A float with the arithmetic of the EE, so a native function gives the same bits as the guest code
// that it replaces. The rules are those of sys_ps2_float.h: chopped results, no infinity and no
// NaN.
#pragma once
#include "sys/sys_ps2_float.h"
#include <bit>
#include <cstdint>

/** One float of guest memory or of a guest register, which computes as the EE does. */
struct EeFloat {
    uint32_t bits = 0;

    constexpr EeFloat() = default;
    constexpr EeFloat(float value) : bits(std::bit_cast<uint32_t>(value)) {}

    /** Takes the bits of a register as they are. */
    static constexpr EeFloat raw(uint32_t word) {
        EeFloat value;
        value.bits = word;
        return value;
    }
    /** Converts a signed integer, chopped. */
    static constexpr EeFloat of(int32_t value) {
        return raw(ps2fp::itof(static_cast<uint32_t>(value), 0));
    }
    /** The value as a host float, bit for bit. */
    constexpr float host() const {
        return std::bit_cast<float>(bits);
    }
    /** The value as an integer, chopped and saturated. */
    constexpr int32_t whole() const {
        return static_cast<int32_t>(ps2fp::ftoi(bits, 0));
    }
    /** The bits without the sign. */
    constexpr uint32_t magnitude() const {
        return bits & ps2fp::kMagnitude;
    }
    constexpr bool negative() const {
        return (bits & ps2fp::kSign) != 0;
    }
    constexpr EeFloat absolute() const {
        return raw(magnitude());
    }

    constexpr EeFloat operator-() const {
        return raw(bits ^ ps2fp::kSign);
    }
    friend constexpr EeFloat operator+(EeFloat a, EeFloat b) {
        return raw(ps2fp::add(a.bits, b.bits));
    }
    friend constexpr EeFloat operator-(EeFloat a, EeFloat b) {
        return raw(ps2fp::sub(a.bits, b.bits));
    }
    /** The factors do not commute: the EE can give another last bit for b * a. */
    friend constexpr EeFloat operator*(EeFloat a, EeFloat b) {
        return raw(ps2fp::mul(a.bits, b.bits));
    }
    friend constexpr EeFloat operator/(EeFloat a, EeFloat b) {
        return raw(ps2fp::div(a.bits, b.bits));
    }
    constexpr EeFloat &operator+=(EeFloat other) {
        return *this = *this + other;
    }
    constexpr EeFloat &operator-=(EeFloat other) {
        return *this = *this - other;
    }
    constexpr EeFloat &operator*=(EeFloat other) {
        return *this = *this * other;
    }
    friend constexpr bool operator==(EeFloat a, EeFloat b) {
        return ps2fp::equal(a.bits, b.bits);
    }
    friend constexpr bool operator<(EeFloat a, EeFloat b) {
        return ps2fp::less(a.bits, b.bits);
    }
    friend constexpr bool operator>(EeFloat a, EeFloat b) {
        return b < a;
    }
    friend constexpr bool operator<=(EeFloat a, EeFloat b) {
        return !(b < a);
    }
    friend constexpr bool operator>=(EeFloat a, EeFloat b) {
        return !(a < b);
    }
};
static_assert(sizeof(EeFloat) == sizeof(uint32_t));
