// SPDX-License-Identifier: GPL-3.0-or-later
// The PS2 float values that EE COP1 and VU0 macro mode share.
#include "dfs_check.h"
#include "sys/sys_ps2_float.h"
#include <cassert>

namespace ps = ps2fp;

namespace {
constexpr uint32_t one = 0x3F800000, two = 0x40000000, three = 0x40400000, four = 0x40800000,
                   six = 0x40C00000, half = 0x3F000000, neg = ps::kSign, big = ps::kMax;
} // namespace

static int test_main() {
    // Exact values come out as IEEE gives them.
    assert(ps::add(one, two) == three && ps::sub(three, one) == two && ps::mul(two, three) == six);
    assert(ps::div(six, three) == two && ps::sqrt(four) == two && ps::sqrt(four | neg) == two);
    assert(ps::rsqrt(one, four) == half && ps::madd(one, two, two) == 0x40A00000);
    assert(ps::msub(six, two, two) == two && ps::sub(one, one) == 0);

    // Results are chopped: one and three quarters of a unit still give one.
    assert(ps::add(one, 0x33C00000) == one);
    assert(ps::add(one | neg, 0xB3C00000) == (one | neg));

    // The adder drops an operand 25 binades down, so 1 - 2^-30 stays 1.
    assert(ps::sub(one, 0x30800000) == one);
    // And the bits the smaller operand loses in alignment: chopping alone would give 0x3F7FFFFD.
    assert(ps::sub(one, 0x34000001) == 0x3F7FFFFE);

    // The multiplier is one unit low for this pair, on the console as here.
    assert(ps::mul(one, 0x3FFFFFFF) == 0x3FFFFFFE);
    assert(ps::mul(0x3FFFFFFF, one) == 0x3FFFFFFF);

    // No infinity or NaN: overflow and the top binade give the largest value.
    assert(ps::add(big, big) == big && ps::mul(big | neg, two) == (big | neg));
    assert(ps::add(0x7F800000, 0) == big && ps::add(0xFFFFFFFF, 0) == (big | neg));

    // Denormals are signed zeros, as operands and as results.
    assert(ps::add(0x00000001, one) == one && ps::mul(0x00400000, two) == 0);
    assert(ps::mul(0x80400000, two) == neg && ps::mul(0x00800000, half) == 0);
    assert(ps::sub(0x00800001, 0x00800000) == 0);
    assert(ps::add(neg, neg) == neg && ps::add(0, neg) == 0);

    // A zero divisor gives the largest value.
    assert(ps::div(one, 0) == big && ps::div(one | neg, 0) == (big | neg));
    assert(ps::div(one, neg) == (big | neg) && ps::div(0, 0) == big && ps::rsqrt(one, 0) == big);

    // Conversions chop and saturate.
    assert(ps::itof(16777219, 0) == 0x4B800001 && ps::itof(16, 4) == one && ps::itof(0, 4) == 0);
    assert(ps::ftoi(0xBFC00000, 0) == 0xFFFFFFFF && ps::ftoi(one, 4) == 16);
    assert(ps::ftoi(big, 0) == 0x7FFFFFFF && ps::ftoi(big | neg, 0) == 0x80000000);

    // Compares read zeros alike, max and min order by sign and magnitude.
    assert(ps::equal(0, neg) && ps::equal(0x00000001, 0) && ps::less(two | neg, one | neg));
    assert(ps::less(one, two) && !ps::less(neg, 0));
    assert(ps::max(one | neg, two | neg) == (one | neg));
    assert(ps::min(one | neg, two | neg) == (two | neg));
    assert(ps::max(neg, 0) == 0 && ps::min(neg, 0) == neg && ps::max(one, two) == two);
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
