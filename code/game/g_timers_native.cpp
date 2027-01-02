// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_timers_native.h"
#include "g_ee_float.h"

namespace {
/** What a timer does: fire once, fire again and again, or wait to be released. */
enum TimerKind : int32_t { kTimerOnce = 0, kTimerRepeats = 1, kTimerFired = 2 };

/** One timer of the guest. */
struct GameTimer {
    int32_t kind;
    int32_t count;  /**< Frames left for one that fires once, frames passed for one that repeats. */
    int32_t frame;  /**< The game frame of its last tick. */
    EeFloat period; /**< In frames, for one that repeats. */
    uint32_t argument;
    uint32_t callback; /**< The guest address of the function that it runs. */
};
constexpr int kTimerRecordBytes = 24;
static_assert(sizeof(GameTimer) == kTimerRecordBytes);

/** The most timers that the game can hold. */
constexpr int32_t kMostTimers = 75;

/** One timer by its number. */
GameTimer &timer(const GuestCall &call, int32_t i) {
    return call.memory<GameTimer>(call.globals.timers, kMostTimers)[i];
}

/** Runs the function that a timer holds. It belongs to the unit that started the timer. */
void fire(GuestCall &call, int32_t i) {
    const GameTimer held = timer(call, i);
    call.nestedCall(held.callback, 0, {held.argument});
}

/** Moves a timer on by some frames and fires it when it is due. The function of a timer may start
 *  another one, so the record is read again after it. */
void advance(GuestCall &call, int32_t i, int32_t frames) {
    GameTimer &t = timer(call, i);
    if (t.kind == kTimerOnce) {
        t.count -= frames;
        if (t.count <= 0) {
            fire(call, i);
            t.kind = kTimerFired;
        }
    } else if (t.kind == kTimerRepeats) {
        t.count += frames;
        if (t.period <= EeFloat::of(t.count)) {
            fire(call, i);
            t.count = (EeFloat::of(t.count) - t.period).whole();
        }
    }
}

/** Releases one timer by moving the last one into its place. */
void release(GuestCall &call, int32_t i) {
    uint32_t &count = call.slot(call.globals.numtimers);
    const auto last = static_cast<int32_t>(count) - 1;
    if (i != last) {
        timer(call, i) = timer(call, last);
    }
    --count;
}
} // namespace

/** Clears the timer count. */
void TimersUnit::timerRestart() {
    slot(globals.numtimers) = 0;
}

/** Clears the timer count for a new level. */
void TimersUnit::timerReset() {
    timerRestart();
}

/** Starts a timer and returns its number, or -1 when the game holds too many. */
void TimersUnit::timerNew() {
    const int32_t i = sword(globals.numtimers);
    if (i >= kMostTimers) {
        return result(-1);
    }
    const EeFloat frames =
        EeFloat(ctx->f[kFpArg0]) * EeFloat(static_cast<float>(globals.frameRate));
    GameTimer &t = timer(*this, i);
    t.kind = sarg(0);
    t.argument = arg(1);
    t.frame = sword(globals.gameframe);
    t.callback = arg(2);
    if (t.kind == kTimerOnce) {
        t.count = frames.whole();
    } else if (t.kind == kTimerRepeats) {
        t.count = 0;
        t.period = frames;
    }
    slot(globals.numtimers) = static_cast<uint32_t>(i) + 1;
    result(i);
}

/** Moves every timer on to this game frame, then releases the ones that fired for good. */
void TimersUnit::timerTick() {
    for (int32_t i = 0; i < sword(globals.numtimers); ++i) {
        GameTimer &t = timer(*this, i);
        const int32_t last = t.frame;
        t.frame = sword(globals.gameframe);
        advance(*this, i, t.frame - last);
    }
    for (int32_t i = sword(globals.numtimers) - 1; i >= 0; --i) {
        if (timer(*this, i).kind == kTimerFired) {
            release(*this, i);
        }
    }
}

/** Releases one timer by moving the last timer into its place. */
void TimersUnit::timerRelease() {
    release(*this, sarg(0));
}
