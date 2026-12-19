// SPDX-License-Identifier: GPL-3.0-or-later
// The one timing module. Every wait, frame cap and menu period in the program goes through here:
// the guest kernel idle wait, the menu loop, and the gameplay frame cap. The arithmetic is pure
// integer so tests drive it with fake clocks. Only sleep_until and sleep_for touch the host.
#pragma once
#include <cstdint>

namespace dfs::sys {
// One guest field. NTSC is 60000/1001 Hz rounded down to whole nanoseconds, PAL is 50 Hz.
inline constexpr uint64_t kNtscFieldNs = 16683333;
inline constexpr uint64_t kPalFieldNs = 20000000;

// A wait is a coarse sleep that ends early, then short naps until the deadline. Waits at or under
// the margin only nap.
inline constexpr uint64_t kSleepMarginNs = 1500000;
inline constexpr uint64_t kSleepMinNs = 2000000;
inline constexpr uint64_t kNapNs = 200000;
// The coarse part of a wait of wait_ns, zero when it is too short to sleep.
uint64_t coarse_sleep_ns(uint64_t wait_ns);

// The frame cap option: Auto follows the display, Fixed holds cap_hz, Max never skips a field.
enum class CapPolicy : int { Auto = 0, Fixed = 1, Max = 2 };
// What the options ask of the frame loop: a cap in Hz, zero for none, and whether the display holds
// the frame to its refresh. Menus and gameplay both read it, so the cap and the unlock cannot
// disagree.
struct FramePolicy {
    int cap_hz;
    bool vsync;
};
// With unlock set, the gameplay cap is gone and every field is shown.
FramePolicy frame_policy(int cap_policy, int cap_hz, int vsync, bool unlock = false);

// The simulation clock. A tick is one guest field. A rate is ticks per per_ns nanoseconds, kept as
// two integers: NTSC is 60000 ticks per 1001 s, PAL is 50 per 1 s. The start time of tick n is
// floor(n * per_ns / ticks) from a fixed origin, so no rounding of the period accumulates and a
// replay sees the same grid.
struct TickRate {
    uint64_t ticks;
    uint64_t per_ns;
    bool operator==(const TickRate &o) const {
        return ticks == o.ticks && per_ns == o.per_ns;
    }
};
inline constexpr TickRate kNtscRate{60000, 1001000000000ull};
inline constexpr TickRate kPalRate{50, 1000000000ull};
inline constexpr TickRate tick_rate(bool pal) {
    return pal ? kPalRate : kNtscRate;
}
// The rate whose field is period_ns: the two guest rates by their rounded field, else one tick per
// period_ns.
TickRate tick_rate_for_period(uint64_t period_ns);
uint64_t tick_start_ns(uint64_t tick, TickRate rate);
uint64_t tick_start_ns(uint64_t tick, bool pal);
// The tick that holds elapsed_ns after the origin: the largest tick that starts at or before it.
uint64_t tick_at(uint64_t elapsed_ns, TickRate rate);
uint64_t tick_at(uint64_t elapsed_ns, bool pal);

// Where a time sits inside one tick, as the integer remainder rem of length len, rem <= len. The
// value is rem / len, exactly zero at the start of the tick and exactly one at its end.
struct TickAlpha {
    uint64_t rem = 0, len = 1;
    double value() const {
        return rem >= len ? 1.0 : double(rem) / double(len);
    }
};

// The one tick clock, shared by the frame loop and the simulation. It owes whole ticks from a wall
// clock and nothing else: the step is told how many ticks to run and never sees wall time. A stall
// longer than max_catch_up ticks drops the surplus wall time, so no delivered tick is shortened or
// stretched and the grid keeps its phase. Pure integer, so tests drive it with fake times.
class TickClock {
  public:
    TickClock(TickRate rate, uint32_t max_catch_up) : rate_(rate), max_catch_up_(max_catch_up) {}
    // Changing the rate re-anchors at the next advance.
    void set_rate(TickRate rate) {
        if (!(rate == rate_)) {
            rate_ = rate;
            restart();
        }
    }
    TickRate rate() const {
        return rate_;
    }
    // Ticks to step at now_ns, at most max_catch_up. The first call only anchors the origin.
    uint32_t advance(uint64_t now_ns);
    // The wall time of the next tick start, zero before the first advance.
    uint64_t next_ns() const {
        return anchored_ ? origin_ns_ + tick_start_ns(grid_ + 1, rate_) : 0;
    }
    // Where now_ns sits between the last tick reached and the next one.
    TickAlpha alpha(uint64_t now_ns) const;
    uint64_t delivered() const {
        return delivered_;
    }
    // Grid ticks of wall time dropped by stalls. Never a delivered tick.
    uint64_t dropped() const {
        return grid_ - delivered_;
    }
    // Moves the schedule by time the guest was not running, such as a pause.
    void skip(uint64_t ns) {
        if (anchored_)
            origin_ns_ += ns;
    }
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
// Where elapsed_ns sits between the start of its tick and the start of the next, in [0, 1].
// Presentation blends the previous and current state by this much. The step itself never reads it.
double tick_alpha(uint64_t elapsed_ns, bool pal);
// The same for a tick known by its start and length: where now_ns sits in it, clamped to [0, 1].
double alpha_within(uint64_t now_ns, uint64_t start_ns, uint64_t length_ns);

// Unlocked presentation. The rate the host presents at between ticks, zero when the host shows one
// picture per tick: unlock off, or a fixed cap at or under the tick rate. Auto and Max aim at
// kUnlockedHz and a fixed cap above 60 Hz is honoured up to kUnlockedMaxHz.
inline constexpr int kUnlockedHz = 144;
inline constexpr int kUnlockedMaxHz = 1000;
int unlocked_present_hz(bool unlock, int cap_policy, int cap_hz);
// When to present again inside the tick that began at tick_start_ns, or zero when the tick has no
// room left. The next present must end guard_ns before the next tick begins, so presenting never
// delays the simulation.
uint64_t next_extra_present_ns(uint64_t tick_start_ns, uint64_t tick_ns, uint64_t last_present_ns,
                               int present_hz, uint64_t guard_ns);

// How long a menu waits for a window event before it redraws, in whole milliseconds, one guest
// field rounded up.
int menu_event_wait_ms();

// Host time to wait after a menu frame that began at frame_start_ns so menu frames run one period
// apart.
uint64_t menu_wait_ns(uint64_t frame_start_ns, uint64_t now_ns, uint64_t period_ns);

// The gameplay frame cap. Call due once per guest field. A cap of zero or less never skips a field.
class Pacer {
    uint64_t next_ns = 0;
    uint64_t last_ns = 0, field_ns = 0;
    int hz = 0, every = 0, counted = 0;

  public:
    bool due(uint64_t now_ns, int cap_hz);
};

// The guest idles when no thread is ready. The host may use that time, such as presenting again
// above the tick rate. The hook is told the deadline and must return before it. It runs on the
// guest thread.
using IdleHook = void (*)(uint64_t deadline_ns);
void set_idle_hook(IdleHook hook);
// Waits until deadline_ns, running the idle hook first when one is set.
void idle_until(uint64_t deadline_ns);

void sleep_until(uint64_t deadline_ns); // on the monotonic clock
void sleep_for(uint64_t ns);
} // namespace dfs::sys
