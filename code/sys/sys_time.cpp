// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_time.h"
#include "sys_public.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <string>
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
/** The part of a period, as a divisor, that a tick may miss a whole number of periods by. */
constexpr uint64_t kPeriodToleranceDivisor = 50;
} // namespace

/** See the header: a wait that is long enough sleeps coarsely and ends early. */
uint64_t coarse_sleep_ns(uint64_t wait_ns) {
    return wait_ns > kSleepMinNs ? wait_ns - kSleepMarginNs : 0;
}

/** Throws when the step clock refused a call, which only a wrong rate can make it do. */
static void stepped(int status) {
    if (status != MOTECH_OK) {
        throw std::logic_error(std::string("Simulation clock: ") + motech_status_name(status));
    }
}

void SimClock::set_rate(MoTechTickRate rate) {
    if (!motech_tick_rate_equal(rate, clock_.rate)) {
        clock_.rate = rate;
        restart();
    }
}

uint32_t SimClock::advance(uint64_t now_ns) {
    if (!anchored_) {
        stepped(motech_step_clock_init(&clock_, clock_.rate));
        anchored_ = true;
        last_ns_ = now_ns;
        return 0;
    }
    if (now_ns <= last_ns_) {
        return 0;
    }
    stepped(motech_step_clock_add(&clock_, static_cast<double>(now_ns - last_ns_) /
                                               static_cast<double>(kNsPerSecond)));
    last_ns_ = now_ns;
    uint32_t run = 0;
    while (run < max_catch_up_ && motech_step_clock_take(&clock_)) {
        ++run;
    }
    (void)motech_step_clock_drop(&clock_); // what a stall owes past the limit never runs
    return run;
}

uint64_t SimClock::next_ns() const {
    if (!anchored_) {
        return 0;
    }
    constexpr double kHalf = 0.5;
    const uint64_t held = clock_.elapsed_ns + (clock_.sub_ns >= kHalf ? 1 : 0);
    const uint64_t start = motech_tick_rate_time_ns(clock_.rate, clock_.steps + 1);
    return last_ns_ + (start > held ? start - held : 0);
}

void SimClock::skip(uint64_t ns) {
    if (anchored_) {
        last_ns_ += ns;
    }
}

void SimClock::restart() {
    clock_ = {clock_.rate, 0, 0, 0.0};
    anchored_ = false;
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

uint64_t picture_period_ns(uint64_t tick_ns, uint32_t cap_mhz) {
    if (cap_mhz == MOTECH_FRAME_LIMIT_UNCAPPED) {
        return 0;
    }
    const uint64_t period = cap_period_ns(cap_mhz);
    const uint64_t whole = (tick_ns + period / 2) / period * period;
    const uint64_t off = whole > tick_ns ? whole - tick_ns : tick_ns - whole;
    return whole != 0 && off <= period / kPeriodToleranceDivisor ? period : 0;
}

uint64_t PictureTime::picture(uint64_t wake_ns, uint64_t period_ns) {
    if (period_ns == 0) {
        *this = {};
        return wake_ns;
    }
    if (!clock_.started) {
        origin_ns_ = wake_ns;
    }
    const double step = motech_picture_clock_step(&clock_, wake_ns, static_cast<double>(period_ns));
    given_ns_ += step * static_cast<double>(kNsPerSecond);
    return origin_ns_ + static_cast<uint64_t>(std::llround(given_ns_));
}

/** Presents with no cap: one draw after another until the wait or the room of the tick ends. */
static int present_back_to_back(const IdleSchedule &plan, Cadence &cadence,
                                const std::function<uint64_t(uint64_t)> &wait,
                                const std::function<uint64_t(double)> &draw) {
    const uint64_t room = plan.tick_ns > plan.guard_ns ? plan.tick_ns - plan.guard_ns : 0;
    const uint64_t end = std::min(plan.until_ns, plan.tick_start_ns + room);
    int count = 0;
    while (std::max(cadence.slot_ns, plan.tick_start_ns) < end) {
        const uint64_t at = wait(std::max(cadence.slot_ns, plan.tick_start_ns));
        if (at >= end) {
            break;
        }
        const uint64_t shown = cadence.time.picture(at, 0);
        cadence.slot_ns = draw(alpha_within(shown, plan.tick_start_ns, plan.tick_ns));
        ++count;
    }
    return count;
}

/** See the header: the extra presents of one wait, on the cadence of the tick. */
int present_between(const IdleSchedule &plan, Cadence &cadence,
                    const std::function<uint64_t(uint64_t)> &wait,
                    const std::function<uint64_t(double)> &draw) {
    const uint64_t step_ns = picture_period_ns(plan.tick_ns, plan.cap_mhz);
    if (cadence.tick_shown_ns != plan.tick_start_ns) {
        cadence.tick_shown_ns = plan.tick_start_ns;
        (void)cadence.time.picture(plan.tick_start_ns, step_ns);
    }
    if (plan.cap_mhz == MOTECH_FRAME_LIMIT_UNCAPPED) {
        return present_back_to_back(plan, cadence, wait, draw);
    }
    int count = 0;
    while (const uint64_t next = next_extra_present_ns(
               plan.tick_start_ns, plan.tick_ns, cadence.slot_ns, plan.cap_mhz, plan.guard_ns)) {
        if (next >= plan.until_ns) {
            break;
        }
        const uint64_t at = wait(next);
        if (at >= plan.until_ns) {
            break; // the presenter had no turn to give in this wait
        }
        const uint64_t shown = cadence.time.picture(at, step_ns);
        const uint64_t done = draw(alpha_within(shown, plan.tick_start_ns, plan.tick_ns));
        ++count;
        const uint64_t period = cap_period_ns(plan.cap_mhz);
        cadence.slot_ns = std::max(next, done > period ? done - period : 0);
        if (done >= plan.until_ns) {
            break;
        }
    }
    return count;
}

void RecentCosts::add(uint64_t ns) {
    ns_[next_] = ns;
    next_ = (next_ + 1) % ns_.size();
    count_ = std::min(count_ + 1, ns_.size());
}

uint64_t RecentCosts::usual_longest() const {
    auto sorted = ns_; // the unused places are zero and come last
    const auto at = sorted.begin() + static_cast<std::ptrdiff_t>(count_ / kPaceHiccupShare);
    std::nth_element(sorted.begin(), at, sorted.end(), std::greater<>{});
    return *at;
}

uint64_t RecentCosts::shortest() const {
    const auto end = ns_.begin() + static_cast<std::ptrdiff_t>(count_);
    return count_ == 0 ? 0 : *std::min_element(ns_.begin(), end);
}

void PresentPacer::set_period(uint64_t period_ns) {
    if (period_ns != period_ns_) {
        const bool open = open_, showing = showing_;
        *this = {};
        period_ns_ = period_ns;
        open_ = open;
        showing_ = showing;
    }
}

uint64_t PresentPacer::deadline_ns() const {
    if (period_ns_ == 0 || refresh_ns_ == 0) {
        return 0;
    }
    const uint64_t refresh = refresh_ns_ + period_ns_;
    const uint64_t lead = work_.usual_longest() + margin_ns_;
    return refresh > lead ? refresh - lead : 0;
}

uint64_t PresentPacer::take_at(uint64_t now_ns) {
    const uint64_t deadline = deadline_ns();
    if (deadline > now_ns) {
        planned_ns_ = deadline;
        return deadline;
    }
    return now_ns;
}

void PresentPacer::taken(uint64_t now_ns) {
    // A late wake up is part of the cost, so the next take leaves room for it.
    const bool timed = planned_ns_ != 0 && planned_ns_ <= now_ns;
    started_ns_ = timed ? planned_ns_ : now_ns;
    const uint64_t refresh = refresh_ns_ + period_ns_;
    const bool ahead = refresh_ns_ != 0 && refresh > now_ns;
    aim_ns_ = ahead ? refresh : 0;
    planned_ns_ = 0;
    showing_ = open_ = true;
}

void PresentPacer::learn(uint64_t ready_ns, uint64_t screen_ns) {
    const bool missed = screen_ns > aim_ns_ + period_ns_ / 2;
    strikes_ = missed && ready_ns + margin_ns_ <= aim_ns_ ? strikes_ + 1 : 0;
    if (strikes_ == kPaceStrikes) {
        // The drawings kept their margin, so the display closes earlier than the margin allows.
        margin_ns_ = std::min(margin_ns_ + kPaceStepNs, period_ns_);
        strikes_ = 0;
    }
    calm_ = missed ? 0 : calm_ + 1;
    if (calm_ == kPaceCalmShows) {
        margin_ns_ = std::max(margin_ns_ - kPaceStepNs, kPaceMarginNs);
        calm_ = 0;
    }
}

void PresentPacer::place_refresh(uint64_t screen_ns) {
    const uint64_t passed = screen_ns > refresh_ns_ ? screen_ns - refresh_ns_ : 0;
    const bool known = period_ns_ != 0 && refresh_ns_ != 0;
    if (!known || passed > kPaceGridPeriods * period_ns_) {
        refresh_ns_ = screen_ns;
        return;
    }
    const uint64_t expected = refresh_ns_ + (passed + period_ns_ / 2) / period_ns_ * period_ns_;
    refresh_ns_ =
        screen_ns > expected ? expected + (screen_ns - expected) / kPaceLateDivisor : screen_ns;
}

void PresentPacer::shown(uint64_t ready_ns, uint64_t screen_ns) {
    showing_ = false;
    work_.add(ready_ns > started_ns_ ? ready_ns - started_ns_ : 0);
    if (aim_ns_ != 0) {
        learn(ready_ns, screen_ns);
    }
    place_refresh(screen_ns);
}

void PresentPacer::skipped() {
    showing_ = false;
}

std::optional<uint64_t> PresentPacer::turn_at() const {
    if (!open_) {
        return std::nullopt;
    }
    if (period_ns_ == 0) {
        // The shows follow each other, so the picture is done when the one before it is.
        const uint64_t work = work_.shortest(), made = made_.usual_longest();
        return started_ns_ + (work > made ? work - made : 0);
    }
    if (showing_) {
        return std::nullopt;
    }
    const uint64_t deadline = deadline_ns(), made = made_.usual_longest();
    return deadline > made ? deadline - made : 0;
}

void PresentPacer::begin_turn(uint64_t began_ns) {
    open_ = false;
    began_ns_ = began_ns;
}

void PresentPacer::handed_over(uint64_t now_ns) {
    if (began_ns_ != 0) {
        made_.add(now_ns > began_ns_ ? now_ns - began_ns_ : 0);
        began_ns_ = 0;
    }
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
