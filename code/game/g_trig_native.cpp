// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_trig_native.h"
#include "g_ee_math.h"

namespace {
/** The steps of the sine table over a full turn. */
constexpr int32_t kSineSteps = 2048;
constexpr EeFloat kFullTurn = 6.2831855f;
} // namespace

/** Fills the sine table of the game. */
void TrigUnit::trigMake() {
    auto *const table = memory<EeFloat>(globals.g_SinTable, kSineSteps);
    constexpr EeFloat step = 1.0f / kSineSteps;
    for (int32_t i = 0; i < kSineSteps; ++i) {
        table[i] = ee_sin(EeFloat::of(i) * step * kFullTurn);
    }
}
