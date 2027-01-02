// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_timers_native.h"

namespace {
/** Record offsets, sizes and limits of timer/timers.c. */
constexpr int kTimerRecordBytes = 24;
} // namespace

/** Clears the timer count. */
void TimersUnit::timerRestart() {
    slot(globals.numtimers) = 0;
}

/** Clears the timer count through the restart routine. */
void TimersUnit::timerReset() {
    timerRestart();
}

/** Releases one timer by moving the last timer into its place. */
void TimersUnit::timerRelease() {
    auto &count = slot(globals.numtimers);
    if (arg(0) != count - 1) {
        auto record = [&](uint32_t i) {
            return memory<uint8_t>(globals.timers + kTimerRecordBytes * i, kTimerRecordBytes);
        };
        std::memcpy(record(arg(0)), record(count - 1), kTimerRecordBytes);
    }
    --count;
}
