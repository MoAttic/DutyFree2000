// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_timer_native.h"
extern "C" {
#include "g_state.h"
}

namespace {
/** Record offsets, sizes and limits of util/timer.c. */
constexpr int kRetraceCountOffset = 44;
constexpr int kRetraceIntervalMask = 127;
constexpr int kRetraceModeOffset = 36;
constexpr int kTimeMakeCountOffset = 28;
constexpr int kTimeMakeModeOffset = 16;
constexpr int kTimerCountRegister = 0x10000800;
constexpr int kTimerModeRegister = 0x10000810;
constexpr int kTimerModeValue = 131;

/** Rewrites the timer mode and count registers through stores that carry the right program counter.
 */
void resetCounter(GuestCall &c, uint32_t modeOffset, uint32_t countOffset) {
    // MMIO traces include the PC of the store, including the return delay slot.
    auto entry = c.ctx->pc & kPhysicalAddressMask;
    c.ctx->pc = entry + modeOffset;
    c.runtime->Store32(c.ram, c.ctx, kTimerModeRegister, kTimerModeValue);
    c.ctx->pc = entry + countOffset;
    c.runtime->Store32(c.ram, c.ctx, kTimerCountRegister, 0);
}
} // namespace

/** Pauses the game or lets it go on. */
void TimerUnit::timePause() {
    dfs_timePause(memory<int32_t>(globals.paused), sarg(0));
}

/** Tells whether the game is paused. */
void TimerUnit::timeGetPause() {
    result(*memory<int32_t>(globals.paused) != 0);
}

/** Sets up the hardware timer registers. */
void TimerUnit::timeMake() {
    resetCounter(*this, kTimeMakeModeOffset, kTimeMakeCountOffset);
}

/** Resets the hardware timer once every retrace interval. */
void TimerUnit::timeTickRetrace() {
    if (!(++slot(globals.framenum) & kRetraceIntervalMask)) {
        resetCounter(*this, kRetraceModeOffset, kRetraceCountOffset);
    }
}
