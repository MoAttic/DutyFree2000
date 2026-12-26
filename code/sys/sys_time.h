// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary
/** The one timing module. Every wait, frame cap and menu period in the program goes through here:
 *  the guest kernel idle wait, the menu loop, and the gameplay frame cap. The arithmetic is pure
 *  integer so tests drive it with fake clocks. Only sleep_until and sleep_for touch the host. */
#pragma once
#include <cstdint>
#include <functional>

namespace dfs::sys {
/** Nanoseconds in a second and in a millisecond. */
inline constexpr uint64_t kNsPerSecond = 1000000000ull;
inline constexpr uint64_t kNsPerMillisecond = 1000000ull;
/** One guest field. NTSC is 60000/1001 Hz rounded down to whole nanoseconds, PAL is 50 Hz. */
inline constexpr uint64_t kNtscFieldNs = 16683333;
inline constexpr uint64_t kPalFieldNs = 20000000;

/** A wait is a coarse sleep that ends early, then short naps until the deadline. Waits at or under
 *  the margin only nap. */
inline constexpr uint64_t kSleepMarginNs = 1500000;
inline constexpr uint64_t kSleepMinNs = 2000000;
inline constexpr uint64_t kNapNs = 200000;
/** Returns the coarse part of a wait of wait_ns, zero when it is too short to sleep. */
uint64_t coarse_sleep_ns(uint64_t wait_ns);

/** The frame cap option: Auto follows the display, Fixed holds cap_hz, Max never skips a field. */
enum class CapPolicy : int { Auto = 0, Fixed = 1, Max = 2 };
/** What the options ask of the frame loop: a cap in Hz, zero for none, and whether the display
 * holds the frame to its refresh. Menus and gameplay both read it, so the cap and the unlock cannot
 *  disagree. */
struct FramePolicy {
    int cap_hz;
    bool vsync;
};
/** Turns the cap options into one policy. With unlock set, the gameplay cap is gone and every field
 *  is shown. */
FramePolicy frame_policy(int cap_policy, int cap_hz, int vsync, bool unlock = false);

/** The simulation clock rate. A tick is one guest field. A rate is ticks per per_ns nanoseconds,
 *  kept as two integers: NTSC is 60000 ticks per 1001 s, PAL is 50 per 1 s. The start time of tick
 *  n is floor(n * per_ns / ticks) from a fixed origin, so no rounding of the period accumulates and
 *  a replay sees the same grid. */
struct TickRate {
    uint64_t ticks;
    uint64_t per_ns;
    /** Compares two rates field by field. */
    bool operator==(const TickRate &o) const {
        return ticks == o.ticks && per_ns == o.per_ns;
    }
};
inline constexpr TickRate kNtscRate = {60000, 1001000000000ull};
inline constexpr TickRate kPalRate = {50, 1000000000ull};
/** Picks the guest rate of a video standard. */
inline constexpr TickRate tick_rate(bool pal) {
    return pal ? kPalRate : kNtscRate;
}
/** Finds the rate whose field is period_ns: the two guest rates by their rounded field, else one
 *  tick per period_ns. */
TickRate tick_rate_for_period(uint64_t period_ns) noexcept;
/** Gives the start time of a tick on the rate grid, in nanoseconds from the origin. */
uint64_t tick_start_ns(uint64_t tick, TickRate rate);
/** Gives the start time of a tick on the grid of a video standard. */
uint64_t tick_start_ns(uint64_t tick, bool pal);
/** Finds the tick that holds elapsed_ns after the origin: the largest tick that starts at or before
 *  it. */
uint64_t tick_at(uint64_t elapsed_ns, TickRate rate);
/** Finds the same tick on the grid of a video standard. */
uint64_t tick_at(uint64_t elapsed_ns, bool pal);

/** Where a time sits inside one tick, as the integer remainder rem of length len, rem <= len. The
 *  value is rem / len, exactly zero at the start of the tick and exactly one at its end. */
struct TickAlpha {
    uint64_t rem = 0, len = 1;
    /** Turns the position into a fraction in [0, 1]. */
    double value() const {
        return rem >= len ? 1.0 : double(rem) / double(len);
    }
};

/** The one tick clock, shared by the frame loop and the simulation. It owes whole ticks from a wall
 *  clock and nothing else: the step is told how many ticks to run and never sees wall time. A stall
 *  longer than max_catch_up ticks drops the surplus wall time, so no delivered tick is shortened or
 *  stretched and the grid keeps its phase. Pure integer, so tests drive it with fake times. */
class TickClock {
  public:
    /** Starts an unanchored clock at a rate with a catch up limit in ticks. */
    TickClock(TickRate rate, uint32_t max_catch_up) noexcept
        : rate_(rate), max_catch_up_(max_catch_up) {}
    /** Changes the rate and re-anchors at the next advance. */
    void set_rate(TickRate rate) {
        if (!(rate == rate_)) {
            rate_ = rate;
            restart();
        }
    }
    /** Reads the rate the clock runs at. */
    TickRate rate() const {
        return rate_;
    }
    /** Returns the ticks to step at now_ns, at most max_catch_up. The first call only anchors the
     *  origin. */
    uint32_t advance(uint64_t now_ns);
    /** Gives the wall time of the next tick start, zero before the first advance. */
    uint64_t next_ns() const {
        return anchored_ ? origin_ns_ + tick_start_ns(grid_ + 1, rate_) : 0;
    }
    /** Tells where now_ns sits between the last tick reached and the next one. */
    TickAlpha alpha(uint64_t now_ns) const;
    /** Counts the ticks handed to the step since the anchor. */
    uint64_t delivered() const {
        return delivered_;
    }
    /** Counts the grid ticks of wall time dropped by stalls. Never a delivered tick. */
    uint64_t dropped() const {
        return grid_ - delivered_;
    }
    /** Moves the schedule by time the guest was not running, such as a pause. */
    void skip(uint64_t ns) {
        if (anchored_) {
            origin_ns_ += ns;
        }
    }
    /** Forgets the anchor so the next advance starts a new grid. */
    void restart() {
        anchored_ = false;
        grid_ = delivered_ = 0;
    }

  private:
    TickRate rate_;
    uint32_t max_catch_up_;
    bool anchored_ = false;
    uint64_t origin_ns_ = 0;
    uint64_t grid_ = 0;      // grid index of the last tick reached, delivered or dropped
    uint64_t delivered_ = 0; // ticks handed to the step since the anchor
};
/** Tells where elapsed_ns sits between the start of its tick and the start of the next, in [0, 1].
 *  Presentation blends the previous and current state by this much. The step itself never reads
 *  it. */
double tick_alpha(uint64_t elapsed_ns, bool pal);
/** Tells the same for a tick known by its start and length: where now_ns sits in it, clamped to
 *  [0, 1]. */
double alpha_within(uint64_t now_ns, uint64_t start_ns, uint64_t length_ns);

/** The highest rate the host presents at between ticks, in Hz. Auto and Max aim at it and a fixed
 *  cap is honoured up to it. */
inline constexpr int kUnlockedMaxHz = 2000;
/** Guest nanoseconds one checkpoint stands for. */
inline constexpr uint64_t kNsPerCheckpoint = 30;
/** Guest nanoseconds one guest call stands for. */
inline constexpr uint64_t kNsPerCall = 25;
/** Guest nanoseconds one VU instruction pair stands for. */
inline constexpr uint64_t kNsPerPair = 3;
/** The guest nanoseconds that a count of checkpoints, calls and instruction pairs stands for. The
 *  work clock runs on these when the guest clock does not follow the wall clock. */
uint64_t work_ns(uint64_t checkpoints, uint64_t calls, uint64_t pairs);
/** The cap at or under which a fixed cap shows one picture per tick, in Hz. */
inline constexpr int kTickRateHz = 60;
/** Gives the unlocked presentation rate, zero when the host shows one picture per tick: unlock off,
 *  or a fixed cap at or under the tick rate. Auto and Max aim at kUnlockedMaxHz and a fixed cap
 *  above 60 Hz is honoured up to it. */
int unlocked_present_hz(bool unlock, int cap_policy, int cap_hz);
/** Finds when to present again inside the tick that began at tick_start_ns, or zero when the tick
 *  has no room left. The next present must end guard_ns before the next tick begins, so presenting
 *  never delays the simulation. */
uint64_t next_extra_present_ns(uint64_t tick_start_ns, uint64_t tick_ns, uint64_t last_present_ns,
                               int present_hz, uint64_t guard_ns);

/** The plan of the extra presents of one wait inside a guest tick. The guest waits for a tick in
 *  short slices, so the end of a wait and the end of the tick are two different times. */
struct IdleSchedule {
    uint64_t until_ns;      /**< The wait ends here, and no present starts at or after it. */
    uint64_t tick_start_ns; /**< When the picture of the tick was shown. */
    uint64_t tick_ns;
    int present_hz;
    uint64_t guard_ns;
};
/** Presents again until the wait of the plan ends, as often as its rate allows inside its tick.
 *  last_ns is the slot of the last present, which the caller keeps from one wait to the next. Wait
 *  sleeps until a time and returns the time it woke. Draw presents the picture at an alpha inside
 *  the tick and returns the time after it. Each present is timed from the slot of the one before,
 * so the cost of a draw and a late wake do not add up, and a host that falls behind makes up one
 *  present at most. Returns the count of presents. */
int present_between(const IdleSchedule &plan, uint64_t &last_ns,
                    const std::function<uint64_t(uint64_t until_ns)> &wait,
                    const std::function<uint64_t(double alpha)> &draw);

/** Tells how long a menu waits for a window event before it redraws, in whole milliseconds, one
 *  guest field rounded up. */
int menu_event_wait_ms();

/** Gives the host time to wait after a menu frame that began at frame_start_ns so menu frames run
 *  one period apart. */
uint64_t menu_wait_ns(uint64_t frame_start_ns, uint64_t now_ns, uint64_t period_ns);

/** The gameplay frame cap. Call due once per guest field. A cap of zero or less never skips a
 *  field. */
class Pacer {
    uint64_t next_ns = 0;
    uint64_t last_ns = 0, field_ns = 0;
    int hz = 0, every = 0, counted = 0;

    /** Restarts the cadence for a new cap. */
    void retarget(uint64_t now_ns, int cap_hz);
    /** Learns the field interval from the spacing of the calls. */
    void learn_field(uint64_t now_ns, uint64_t period);
    /** Tells how many whole fields one cap period spans, zero when it is not a whole number. */
    int whole_fields(uint64_t period) const;
    /** Shows every Nth field and tells whether this one is shown. */
    bool step_fields(uint64_t now_ns, uint64_t period, int fields);
    /** Follows a time grid for a cap that is not a whole number of fields. */
    bool step_grid(uint64_t now_ns, uint64_t period);

  public:
    /** Tells whether the field at now_ns is shown under a cap of cap_hz. A cap above
     *  kUnlockedMaxHz counts as that rate. */
    bool due(uint64_t now_ns, int cap_hz);
};

/** The hook the host runs when the guest idles with no thread ready, such as presenting again above
 *  the tick rate. It is told the deadline and must return before it. It runs on the guest thread.
 */
using IdleHook = void (*)(uint64_t deadline_ns);
/** Installs the idle hook, or removes it with null. */
void set_idle_hook(IdleHook hook);
/** Waits until deadline_ns, running the idle hook first when one is set. */
void idle_until(uint64_t deadline_ns);

/** The host calls a wait makes, so tests drive it with a fake clock. */
struct HostWait {
    uint64_t (*now)();
    void (*sleep)(uint64_t ns);
    void (*nap)();
};
/** Sleeps the coarse part of the way to deadline_ns on the host and naps the rest. */
void wait_until(uint64_t deadline_ns, const HostWait &host);
/** Sleeps until deadline_ns on the monotonic clock. */
void sleep_until(uint64_t deadline_ns);
/** Sleeps for ns nanoseconds on the monotonic clock. */
void sleep_for(uint64_t ns);
} // namespace dfs::sys
