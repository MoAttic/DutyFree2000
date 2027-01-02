// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_rnd_native.h"
extern "C" {
#include "g_util.h"
}

/** Starts the random numbers at a seed. */
void RndUnit::newrndseed() {
    util_newrndseed(memory<uint64_t>(globals.seed), memory<uint32_t>(globals.count), arg(0));
}

/** Returns a random number without counting it. */
void RndUnit::newrnd2() {
    result(util_newrnd2(memory<uint64_t>(globals.seed)));
}

/** Returns a random number and counts it. */
void RndUnit::newrnd() {
    result(util_newrnd(memory<uint64_t>(globals.seed), memory<uint32_t>(globals.count)));
}
