// SPDX-License-Identifier: GPL-3.0-or-later
// The one timing module. Every wait, frame cap and menu period in the program goes through here: the guest kernel
// idle wait, the menu loop, and the gameplay frame cap. The arithmetic is pure integer so tests drive it with fake
// clocks. Only sleep_until and sleep_for touch the host.
#pragma once
#include <cstdint>

namespace dfs::sys {
// One guest field. NTSC is 60000/1001 Hz rounded down to whole nanoseconds, PAL is 50 Hz.
inline constexpr uint64_t kNtscFieldNs = 16683333;
inline constexpr uint64_t kPalFieldNs = 20000000;

// A wait is a coarse sleep that ends early, then short naps until the deadline. Waits at or under the margin only nap.
inline constexpr uint64_t kSleepMarginNs = 1500000;
inline constexpr uint64_t kSleepMinNs = 2000000;
inline constexpr uint64_t kNapNs = 200000;
// The coarse part of a wait of wait_ns, zero when it is too short to sleep.
uint64_t coarse_sleep_ns(uint64_t wait_ns);

// The frame cap option: Auto follows the display, Fixed holds cap_hz, Max never skips a field.
enum class CapPolicy : int { Auto = 0, Fixed = 1, Max = 2 };
// What the options ask of the frame loop: a cap in Hz, zero for none, and whether the display holds the frame to its
// refresh. Menus and gameplay both read it, so the cap and the unlock cannot disagree.
struct FramePolicy {
    int cap_hz;
    bool vsync;
};
FramePolicy frame_policy(int cap_policy, int cap_hz, int vsync);

// How long a menu waits for a window event before it redraws, in whole milliseconds, one guest field rounded up.
int menu_event_wait_ms();

// Host time to wait after a menu frame that began at frame_start_ns so menu frames run one period apart.
uint64_t menu_wait_ns(uint64_t frame_start_ns, uint64_t now_ns, uint64_t period_ns);

// The gameplay frame cap. Call due once per guest field. A cap of zero or less never skips a field.
class Pacer {
    uint64_t next_ns = 0;
    uint64_t last_ns = 0, field_ns = 0;
    int hz = 0, every = 0, counted = 0;
public:
    bool due(uint64_t now_ns, int cap_hz);
};

void sleep_until(uint64_t deadline_ns);  // on the monotonic clock
void sleep_for(uint64_t ns);
}
