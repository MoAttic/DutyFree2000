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

// The simulation clock. A tick is one guest field: 60000/1001 Hz NTSC or 50 Hz PAL. The start time
// of tick n is exact integer arithmetic from a fixed origin, so no rounding of the period
// accumulates and a replay sees the same grid.
uint64_t tick_start_ns(uint64_t tick, bool pal);
// The tick that holds elapsed_ns after the origin.
uint64_t tick_at(uint64_t elapsed_ns, bool pal);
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
