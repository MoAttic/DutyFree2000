// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_timer_native.h"
#include "g_ee_float.h"
#include "g_ee_math.h"
extern "C" {
#include "g_state.h"
}
#include <algorithm>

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

/** The lines that the screen draws in one frame, which is what the timer counts. */
constexpr float kLinesPerFrameNtsc = 262.5f, kLinesPerFramePal = 312.5f;
constexpr uint32_t kPalRate = 50;
/** The frames after which the timer starts again, and the most that one tick may make up for. */
constexpr int32_t kTimerWrapFrames = 128, kMostTickFrames = 5;
/** The pause word of a game that goes on with the next tick. */
constexpr int32_t kPauseEnding = -1;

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

/** The time since the timer started, in frames. */
EeFloat read_time(GuestCall &c) {
    c.runtime->Store32(c.ram, c.ctx, kTimerModeRegister, kTimerModeValue);
    const uint32_t lines = c.runtime->Load32(c.ram, c.ctx, kTimerCountRegister);
    return EeFloat::of(static_cast<int32_t>(lines)) /
           EeFloat(c.globals.frameRate == kPalRate ? kLinesPerFramePal : kLinesPerFrameNtsc);
}

/** The whole frames between two times of the timer, from one up. */
int32_t frames_between(EeFloat from, EeFloat to) {
    int32_t frames = ee_floor((to - from) + EeFloat(0.5f)).whole();
    while (frames < 0) {
        frames += kTimerWrapFrames;
    }
    return std::clamp(frames, 1, kMostTickFrames);
}
} // namespace

/** Returns the time since the timer started, in frames. */
void TimerUnit::timeGet() {
    ctx->f[0] = read_time(*this).host();
}

/** Starts a tick: works out how many frames passed and how many of them the game plays. */
void TimerUnit::timeTickStart() {
    auto *const started = memory<EeFloat>(globals.cpustarttime);
    const EeFloat last = *started;
    *memory<EeFloat>(globals.lastcpustarttime) = last;
    slot(globals.lastcpuendtime) = word(globals.cpuendtime);
    *started = read_time(*this);
    auto &pause = *memory<int32_t>(globals.paused);
    int32_t passed = frames_between(last, *started);
    int32_t played = pause ? 0 : passed;
    if (pause == kPauseEnding) {
        passed = played = 1;
        pause = 0;
    }
    *memory<int32_t>(globals.tickframesi) = passed;
    *memory<int32_t>(globals.updateframesi) = played;
    *memory<int32_t>(globals.tickframenum) += passed;
    *memory<EeFloat>(globals.updateframesf) = EeFloat::of(played);
    *memory<EeFloat>(globals.tickframesf) = EeFloat::of(passed);
}

/** Notes when the work of a tick ended. */
void TimerUnit::timeTickEnd() {
    *memory<EeFloat>(globals.cpuendtime) = read_time(*this);
}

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
