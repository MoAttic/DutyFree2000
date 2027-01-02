// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_zbtest_native.h"
extern "C" {
#include "g_environment.h"
}

namespace {
/** Record offsets, sizes and limits of fx/zbtest.c. */
constexpr int kTwoWordBytes = 8;
constexpr int kZbValCount = 3;

/** Resets the glow, flare and torch counters. */
void clearEffects(GuestCall &c) {
    const auto &e = c.globals;
    c.slot(e.numglows) = 0;
    c.slot(e.numflarefx) = 0;
    c.slot(e.numtorches) = 0;
}
} // namespace

/** Resets the depth test pointers and counters. */
void ZbTestUnit::zbtestRestart() {
    const auto &e = globals;
    slot(e.addptr) = slot(e.testptr) = 2;
    slot(e.drawptr) = 0;
    slot(e.numzbvals) = slot(e.numzbvals + kWordBytes) = slot(e.numzbvals + kTwoWordBytes) = 0;
    clearEffects(*this);
}

/** Clears the depth buffer pointers unless the level restarts. */
void ZbTestUnit::zbtestEnd() {
    if (!word(globals.restart)) {
        slot(globals.zbuffer) = 0;
        auto values = memory<uint32_t>(globals.zbval, kZbValCount);
        values[0] = values[1] = values[2] = 0;
    }
}

/** Advances the depth test add pointer. */
void ZbTestUnit::zbtestAdvanceAddPtr() {
    dfs_advanceDepth(memory<int32_t>(globals.addptr));
}

/** Advances the depth test test pointer. */
void ZbTestUnit::zbtestAdvanceTestPtr() {
    dfs_advanceDepth(memory<int32_t>(globals.testptr));
}

/** Advances the depth test draw pointer and clears its counter. */
void ZbTestUnit::zbtestAdvanceDrawPtr() {
    const auto &e = globals;
    clearEffects(*this);
    slot(e.numzbvals + kWordBytes * word(e.drawptr)) = 0;
    dfs_advanceDepth(memory<int32_t>(e.drawptr));
}
