// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_time.h"
#include "sys_public.h"
#include <algorithm>
#include <cmath>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif

namespace dfs::sys {
namespace {
/** The share of a period a field may arrive early and still take its slot, as a divisor. */
constexpr uint64_t kEarlySlotDivisor = 8;
/** The weight of the old field estimate against the new gap, as a numerator over the divisor. */
constexpr uint64_t kFieldKeepWeight = 7;
constexpr uint64_t kFieldBlendDivisor = 8;
/** The window a cap period must sit in around a whole number of fields to count as that many. */
constexpr double kFieldRatioLow = 0.97;
constexpr double kFieldRatioHigh = 1.03;
/** The longest gap in periods that still teaches the field interval. */
constexpr uint64_t kFieldLearnMaxPeriods = 2;
/** The fewest fields per cap period that make a stride of fields. */
constexpr int kMinStrideFields = 2;
} // namespace

/** See the header: a wait that is long enough sleeps coarsely and ends early. */
uint64_t coarse_sleep_ns(uint64_t wait_ns) {
    return wait_ns > kSleepMinNs ? wait_ns - kSleepMarginNs : 0;
}

/** See the header: the two guest fields map to their exact rates. */
TickRate tick_rate_for_period(uint64_t period_ns) noexcept {
    if (period_ns == kPalFieldNs) {
        return kPalRate;
    }
    if (period_ns == kNtscFieldNs) {
        return kNtscRate;
    }
    return {1, period_ns ? period_ns : 1};
}

// floor(tick * per_ns / ticks) split by whole multiples of ticks so nothing overflows: the
// remainder is under ticks and per_ns is at most 1.001e12.
/** See the header: the start of a tick on the exact grid. */
uint64_t tick_start_ns(uint64_t tick, TickRate rate) {
    return tick / rate.ticks * rate.per_ns + tick % rate.ticks * rate.per_ns / rate.ticks;
}

/** See the header: the grid of a video standard. */
uint64_t tick_start_ns(uint64_t tick, bool pal) {
    return tick_start_ns(tick, tick_rate(pal));
}

/** See the header: the tick that holds a time. */
uint64_t tick_at(uint64_t elapsed_ns, TickRate rate) {
    // The largest tick whose start, rounded down, is at or before elapsed_ns, that is
    // floor(((elapsed_ns + 1) * ticks - 1) / per_ns).
    const uint64_t x = elapsed_ns + 1;
    const uint64_t whole = x / rate.per_ns, part = x % rate.per_ns;
    return whole * rate.ticks + (part ? (part * rate.ticks - 1) / rate.per_ns : -1ull);
}

/** See the header: the tick of a time on a video standard. */
uint64_t tick_at(uint64_t elapsed_ns, bool pal) {
    return tick_at(elapsed_ns, tick_rate(pal));
}

/** See the header: owes whole ticks and drops wall time past the catch up limit. */
uint32_t TickClock::advance(uint64_t now_ns) {
    if (!anchored_) {
        anchored_ = true;
        origin_ns_ = now_ns;
        grid_ = delivered_ = 0;
        return 0;
    }
    if (now_ns <= origin_ns_) {
        return 0;
    }
    const uint64_t reached = tick_at(now_ns - origin_ns_, rate_);
    if (reached <= grid_) {
        return 0;
    }
    const uint64_t owed = reached - grid_;
    const uint32_t run = owed > max_catch_up_ ? max_catch_up_ : static_cast<uint32_t>(owed);
    delivered_ += run;
    grid_ = reached; // the surplus owed - run is wall time dropped, the phase stays on the grid
    return run;
}

/** See the header: the position of a time inside the current tick. */
TickAlpha TickClock::alpha(uint64_t now_ns) const {
    if (!anchored_) {
        return {0, 1};
    }
    const uint64_t start = tick_start_ns(grid_, rate_);
    const uint64_t len = tick_start_ns(grid_ + 1, rate_) - start;
    const uint64_t at = now_ns > origin_ns_ ? now_ns - origin_ns_ : 0;
    const uint64_t inside = at - start < len ? at - start : len;
    return {at <= start ? 0 : inside, len};
}

/** See the header: the clamped position inside the tick that holds elapsed_ns. */
double tick_alpha(uint64_t elapsed_ns, bool pal) {
    const uint64_t tick = tick_at(elapsed_ns, pal);
    const uint64_t start = tick_start_ns(tick, pal);
    const uint64_t length = tick_start_ns(tick + 1, pal) - start;
    const double alpha = double(elapsed_ns - start) / double(length);
    const double capped = alpha > 1.0 ? 1.0 : alpha;
    return alpha < 0.0 ? 0.0 : capped;
}

/** See the header: the clamped position inside a tick known by start and length. */
double alpha_within(uint64_t now_ns, uint64_t start_ns, uint64_t length_ns) {
    if (length_ns == 0 || now_ns >= start_ns + length_ns) {
        return 1.0;
    }
    return now_ns <= start_ns ? 0.0 : double(now_ns - start_ns) / double(length_ns);
}

/** See the header: the period of a cap, rounded up. */
uint64_t cap_period_ns(uint32_t cap_mhz) {
    const uint64_t scale = kNsPerSecond * MOTECH_MILLIHERTZ_PER_HERTZ;
    return (scale + cap_mhz - 1) / cap_mhz;
}

/** See the header: the next extra present time, or zero when the tick is full. */
uint64_t next_extra_present_ns(uint64_t tick_start, uint64_t tick_ns, uint64_t last_present_ns,
                               uint32_t cap_mhz, uint64_t guard_ns) {
    if (cap_mhz == 0 || tick_ns == 0) {
        return 0;
    }
    const uint64_t period = cap_period_ns(cap_mhz);
    const uint64_t next = (last_present_ns < tick_start ? tick_start : last_present_ns) + period;
    const uint64_t end = tick_start + tick_ns;
    const uint64_t clear = std::max(guard_ns, period);
    return end > clear && next < end - clear ? next : 0;
}

/** Presents with no cap: one draw after another until the wait or the room of the tick ends. */
static int present_back_to_back(const IdleSchedule &plan, uint64_t &last_ns,
                                const std::function<uint64_t(uint64_t)> &wait,
                                const std::function<uint64_t(double)> &draw) {
    const uint64_t room = plan.tick_ns > plan.guard_ns ? plan.tick_ns - plan.guard_ns : 0;
    const uint64_t end = std::min(plan.until_ns, plan.tick_start_ns + room);
    int count = 0;
    while (std::max(last_ns, plan.tick_start_ns) < end) {
        const uint64_t at = wait(std::max(last_ns, plan.tick_start_ns));
        if (at >= end) {
            break;
        }
        last_ns = draw(alpha_within(at, plan.tick_start_ns, plan.tick_ns));
        ++count;
    }
    return count;
}

/** See the header: the extra presents of one wait, on the cadence of the tick. */
int present_between(const IdleSchedule &plan, uint64_t &last_ns,
                    const std::function<uint64_t(uint64_t)> &wait,
                    const std::function<uint64_t(double)> &draw) {
    if (plan.cap_mhz == MOTECH_FRAME_LIMIT_UNCAPPED) {
        return present_back_to_back(plan, last_ns, wait, draw);
    }
    int count = 0;
    while (const uint64_t next = next_extra_present_ns(plan.tick_start_ns, plan.tick_ns, last_ns,
                                                       plan.cap_mhz, plan.guard_ns)) {
        if (next >= plan.until_ns) {
            break;
        }
        const uint64_t at = wait(next);
        const uint64_t done = draw(alpha_within(at, plan.tick_start_ns, plan.tick_ns));
        ++count;
        const uint64_t period = cap_period_ns(plan.cap_mhz);
        last_ns = std::max(next, done > period ? done - period : 0);
        if (done >= plan.until_ns) {
            break;
        }
    }
    return count;
}

/** See the header: one NTSC field rounded up to a whole millisecond. */
int menu_event_wait_ms() {
    return static_cast<int>((kNtscFieldNs + kNsPerMillisecond - 1) / kNsPerMillisecond);
}

/** See the header: the rest of the menu frame period. */
uint64_t menu_wait_ns(uint64_t frame_start_ns, uint64_t now_ns, uint64_t period_ns) {
    if (now_ns <= frame_start_ns) {
        return period_ns;
    }
    const uint64_t spent = now_ns - frame_start_ns;
    return spent >= period_ns ? 0 : period_ns - spent;
}

/** Starts the cadence over for a new cap so the first field is shown at once. */
void Pacer::retarget(uint64_t now_ns, uint32_t cap_mhz) {
    cap = cap_mhz;
    grid = {now_ns, true};
    last_ns = 0;
    every = 0;
}

/** Keeps a running estimate of the field interval from calls that look like consecutive fields. */
void Pacer::learn_field(uint64_t now_ns, uint64_t period) {
    const bool consecutive =
        last_ns && now_ns > last_ns && now_ns - last_ns >= period / kEarlySlotDivisor;
    if (consecutive && now_ns - last_ns <= kFieldLearnMaxPeriods * period) {
        const uint64_t gap = now_ns - last_ns;
        field_ns = field_ns ? (field_ns * kFieldKeepWeight + gap) / kFieldBlendDivisor : gap;
    }
    last_ns = now_ns;
}

/** Counts the fields in one cap period when it is within a few percent of a whole number. */
int Pacer::whole_fields(uint64_t period) const {
    const double ratio = double(period) / double(field_ns);
    const int whole = static_cast<int>(std::lround(ratio));
    const bool exact = ratio > whole * kFieldRatioLow && ratio < whole * kFieldRatioHigh;
    return whole >= kMinStrideFields && exact ? whole : 0;
}

/** Counts fields so a cap that is a whole number of fields, such as 30 on a 59.94 Hz game, shows
 *  every Nth field. A time grid would drift against the fields and slip a field now and then, which
 *  is a visible hitch. */
bool Pacer::step_fields(int fields) {
    if (++counted < fields) {
        return false;
    }
    counted = 0;
    return true;
}

/** See the header: decides per field whether it is shown under a cap. A field that arrives a little
 *  early still takes its slot, so host wakeup jitter cannot push a picture to the following field.
 */
bool Pacer::due(uint64_t now_ns, uint32_t cap_mhz) {
    if (cap_mhz == 0) {
        cap = 0;
        return true;
    }
    if (cap != cap_mhz) {
        retarget(now_ns, cap_mhz);
    }
    const uint64_t period = cap_period_ns(cap);
    // A second call right after the last one is the same field again.
    const bool later = now_ns > last_ns && now_ns - last_ns >= period / kEarlySlotDivisor;
    const bool fresh = !last_ns || later;
    learn_field(now_ns, period);
    if (field_ns) {
        // A new field is never a duplicate, so a cap at the field rate or above shows them all.
        if (double(period) < double(field_ns) * kFieldRatioHigh) {
            return fresh;
        }
        const int fields = whole_fields(period);
        if (fields != every) {
            every = fields;
            counted = fields - 1;
        }
        if (fields) {
            return step_fields(fields);
        }
    }
    return motech_frame_pacer_admit(&grid, now_ns + period / kEarlySlotDivisor, cap) == 1;
}

namespace {
IdleHook g_idle_hook = nullptr;
}

/** See the header: stores the hook the idle wait runs. */
void set_idle_hook(IdleHook hook) {
    g_idle_hook = hook;
}

/** See the header: runs the hook, then finishes the wait. */
void idle_until(uint64_t deadline_ns) {
    if (g_idle_hook) {
        g_idle_hook(deadline_ns);
    }
    sleep_until(deadline_ns);
}

#ifndef _WIN32
/** The nanosecond field of the host, whose width differs between the hosts. */
using HostNanoseconds = decltype(timespec::tv_nsec);
#endif

/** Sleeps the coarse part of a wait on the host. */
static void coarse_sleep(uint64_t coarse) {
#ifdef _WIN32
    Sleep(static_cast<DWORD>(coarse / kNsPerMillisecond));
#else
    timespec ts{static_cast<time_t>(coarse / kNsPerSecond),
                static_cast<HostNanoseconds>(coarse % kNsPerSecond)};
    nanosleep(&ts, nullptr);
#endif
}

/** Takes one short nap, or yields on a host that cannot nap that briefly. */
static void nap() {
#ifdef _WIN32
    YieldProcessor();
#else
    timespec tiny{0, static_cast<HostNanoseconds>(kNapNs)};
    nanosleep(&tiny, nullptr);
#endif
}

/** See the header: a coarse sleep then naps up to the deadline. */
void wait_until(uint64_t deadline_ns, const HostWait &host) {
    const uint64_t now = host.now();
    if (now >= deadline_ns) {
        return;
    }
    if (const uint64_t coarse = coarse_sleep_ns(deadline_ns - now)) {
        host.sleep(coarse);
    }
    while (host.now() < deadline_ns) {
        host.nap();
    }
}

/** See the header: the wait on the clock of this machine. */
void sleep_until(uint64_t deadline_ns) {
    wait_until(deadline_ns, {monotonic_ns, coarse_sleep, nap});
}

/** See the header: a wait relative to now. */
void sleep_for(uint64_t ns) {
    sleep_until(monotonic_ns() + ns);
}

/** See the header: the three kinds of work priced at the original deterministic timing. */
uint64_t work_ns(uint64_t checkpoints, uint64_t calls, uint64_t pairs) {
    return checkpoints * kNsPerCheckpoint + calls * kNsPerCall + pairs * kNsPerPair;
}
} // namespace dfs::sys
