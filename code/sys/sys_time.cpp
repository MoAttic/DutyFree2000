// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_time.h"
#include "sys_public.h"
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif

namespace dfs::sys {
uint64_t coarse_sleep_ns(uint64_t wait_ns) {
    return wait_ns > kSleepMinNs ? wait_ns - kSleepMarginNs : 0;
}

FramePolicy frame_policy(int cap_policy, int cap_hz, int vsync) {
    const bool fixed = cap_policy == static_cast<int>(CapPolicy::Fixed) && cap_hz > 0;
    return {fixed ? cap_hz : 0, vsync != 0};
}

int menu_event_wait_ms() { return static_cast<int>((kNtscFieldNs + 999999) / 1000000); }

uint64_t menu_wait_ns(uint64_t frame_start_ns, uint64_t now_ns, uint64_t period_ns) {
    if (now_ns <= frame_start_ns) return period_ns;
    const uint64_t spent = now_ns - frame_start_ns;
    return spent >= period_ns ? 0 : period_ns - spent;
}

bool Pacer::due(uint64_t now_ns, int cap_hz) {
    if (cap_hz <= 0) {
        hz = 0;
        return true;
    }
    if (hz != cap_hz) {
        hz = cap_hz;
        next_ns = now_ns;
        last_ns = 0;
        every = 0;
    }
    const uint64_t period = 1000000000ULL / hz;
    // Learn the field interval from the calls themselves. A cap that is a whole number of fields, such as 30 on
    // a 59.94 Hz game, shows every Nth field. A time grid would drift against the fields and slip a field now and
    // then, which is a visible hitch.
    if (last_ns && now_ns > last_ns && now_ns - last_ns >= period / 8 && now_ns - last_ns <= 2 * period) {
        const uint64_t gap = now_ns - last_ns;
        field_ns = field_ns ? (field_ns * 7 + gap) / 8 : gap;
    }
    last_ns = now_ns;
    if (field_ns) {
        const double ratio = double(period) / double(field_ns);
        const int whole = int(ratio + 0.5);
        const int fields = whole >= 2 && ratio > whole * 0.97 && ratio < whole * 1.03 ? whole : 0;
        if (fields != every) {
            every = fields;
            counted = fields - 1;
        }
        if (fields) {
            if (++counted < fields) return false;
            counted = 0;
            next_ns = now_ns + period;
            return true;
        }
    }
    // A field that arrives a little early still takes its slot, so host wakeup jitter cannot push a
    // frame to the following field and make the cadence stutter.
    const uint64_t slot_ns = now_ns + period / 8;
    if (slot_ns < next_ns) return false;
    // Keep the original cadence across late uploads. Consume missed slots at once.
    next_ns += (1 + (slot_ns - next_ns) / period) * period;
    return true;
}

void sleep_until(uint64_t deadline_ns) {
    const uint64_t now = monotonic_ns();
    if (now >= deadline_ns) return;
    if (const uint64_t coarse = coarse_sleep_ns(deadline_ns - now)) {
#ifdef _WIN32
        Sleep(static_cast<DWORD>(coarse / 1000000ull));
#else
        timespec ts{(time_t)(coarse / 1000000000ull), (long)(coarse % 1000000000ull)};
        nanosleep(&ts, nullptr);
#endif
    }
    while (monotonic_ns() < deadline_ns) {
#ifdef _WIN32
        YieldProcessor();
#else
        timespec tiny{0, (long)kNapNs};
        nanosleep(&tiny, nullptr);
#endif
    }
}

void sleep_for(uint64_t ns) { sleep_until(monotonic_ns() + ns); }
}
