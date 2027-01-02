// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary
/** The one timing module. Every wait, frame cap and menu period in the program goes through here:
 *  the guest kernel idle wait, the menu loop, and the gameplay frame cap. The ticks of the
 *  simulation come from the step clock of MoTech. Nothing here reads a clock of its own, so tests
 * drive it with fake clocks. Only sleep_until and sleep_for touch the host. */
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
extern "C" {
#include <motech/frame_limit.h>
#include <motech/picture_clock.h>
#include <motech/step.h>
}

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

/** The rate of the simulation, as MoTech holds it: whole ticks in whole nanoseconds. A tick is one
 *  guest field, NTSC is 60000 ticks per 1001 s and PAL is 50 per 1 s. */
inline constexpr MoTechTickRate kNtscRate = {60000, 1001 * MOTECH_NS_PER_SECOND};
inline constexpr MoTechTickRate kPalRate = {50, MOTECH_NS_PER_SECOND};
/** Picks the guest rate of a video standard. */
inline constexpr MoTechTickRate tick_rate(bool pal) {
    return pal ? kPalRate : kNtscRate;
}
/** The length of one tick in whole nanoseconds, rounded down. */
inline constexpr uint64_t tick_ns(MoTechTickRate rate) {
    return rate.period_ns / rate.ticks;
}

/**
 * The one clock of the simulation: the MoTech step clock over the monotonic clock of the host. It
 * decides when a tick runs. The display, its refresh and the time a picture takes have no part in
 * it. The vertical blank interrupt of the guest is what a tick raises and never what starts one. A
 * stall longer than max_catch_up ticks drops the time that is left, and the next tick is then a
 * whole one away. The step is told how many ticks to run and never sees wall time.
 */
class SimClock {
  public:
    /** Starts an unanchored clock at a rate with a catch up limit in ticks. */
    constexpr SimClock(MoTechTickRate rate, uint32_t max_catch_up) noexcept
        : clock_{rate, 0, 0, 0.0}, max_catch_up_(max_catch_up) {}
    /** Changes the rate and anchors anew at the next advance. The same rate changes nothing. */
    void set_rate(MoTechTickRate rate);
    /** Reads the rate the clock runs at. */
    MoTechTickRate rate() const {
        return clock_.rate;
    }
    /** Returns the ticks to step at now_ns, at most max_catch_up. The first call only anchors, and
     *  throws for a rate that MoTech refuses. */
    uint32_t advance(uint64_t now_ns);
    /** Gives the wall time of the next tick, zero before the first advance. */
    uint64_t next_ns() const;
    /** Counts the ticks handed to the step since the anchor. */
    uint64_t delivered() const {
        return clock_.steps;
    }
    /** Moves the schedule by time the guest was not running, such as a pause. */
    void skip(uint64_t ns);
    /** Forgets the anchor so the next advance starts over. */
    void restart();

  private:
    MoTechStepClock clock_; // the first advance starts it
    uint32_t max_catch_up_;
    bool anchored_ = false;
    uint64_t last_ns_ = 0; // the wall time the step clock has been told of
};
/** Tells where now_ns sits in a tick known by its start and length, clamped to [0, 1]. Presentation
 *  blends the previous and current state by this much. The step itself never reads it. */
double alpha_within(uint64_t now_ns, uint64_t start_ns, uint64_t length_ns);

/** Guest nanoseconds one checkpoint stands for. */
inline constexpr uint64_t kNsPerCheckpoint = 30;
/** Guest nanoseconds one guest call stands for. */
inline constexpr uint64_t kNsPerCall = 25;
/** Guest nanoseconds one VU instruction pair stands for. */
inline constexpr uint64_t kNsPerPair = 3;
/** The guest nanoseconds that a count of checkpoints, calls and instruction pairs stands for. The
 *  work clock runs on these when the guest clock does not follow the wall clock. */
uint64_t work_ns(uint64_t checkpoints, uint64_t calls, uint64_t pairs);
/** The time between two pictures at a cap in millihertz, rounded up so that a schedule is never
 *  faster than its cap. */
uint64_t cap_period_ns(uint32_t cap_mhz);
/** Finds when to present again inside the tick that began at tick_start_ns, or zero when the tick
 *  has no room left or cap_mhz is zero. The next present must end guard_ns before the next tick
 *  begins, so presenting never delays the simulation, and it stays a whole period before that tick,
 *  so the picture of the next tick never exceeds the cap. */
uint64_t next_extra_present_ns(uint64_t tick_start_ns, uint64_t tick_ns, uint64_t last_present_ns,
                               uint32_t cap_mhz, uint64_t guard_ns);

/** The plan of the extra presents of one wait inside a guest tick. The guest waits for a tick in
 *  short slices, so the end of a wait and the end of the tick are two different times. */
struct IdleSchedule {
    uint64_t until_ns;      /**< The wait ends here, and no present starts at or after it. */
    uint64_t tick_start_ns; /**< When the picture of the tick was shown. */
    uint64_t tick_ns;
    uint32_t cap_mhz;
    uint64_t guard_ns;
};
/** Gives the period the picture clock locks to: the period of the cap when a tick holds a whole
 *  number of them within 2 percent of one, so the pictures are evenly spaced. Zero for any other
 * cap and for no cap, where the pictures stand at their wake ups as measured. */
uint64_t picture_period_ns(uint64_t tick_ns, uint32_t cap_mhz);

/** The time of the pictures: the MoTech picture clock fed once per picture, so an early or late
 * wake up does not move what a picture shows. The ticks stay on the time as measured. */
class PictureTime {
  public:
    /** Feeds the clock the wake up of one picture and returns the time that picture stands at.
     *  Without a period that is the wake up itself and the clock starts over, since it would even
     *  out pictures that an uneven cap spaces unevenly. */
    uint64_t picture(uint64_t wake_ns, uint64_t period_ns);

  private:
    MoTechPictureClock clock_{};
    uint64_t origin_ns_ = 0;
    double given_ns_ = 0.0; // the steps of the clock since the first picture
};

/** What the extra presents keep from one wait to the next. */
struct Cadence {
    uint64_t slot_ns = 0;                  /**< The slot of the last present. */
    std::optional<uint64_t> tick_shown_ns; /**< The tick picture the clock was last told of. */
    PictureTime time;
};

/** Presents again until the wait of the plan ends, as often as its rate allows inside its tick.
 *  The caller keeps the cadence from one wait to the next. Wait sleeps until a time and returns the
 *  time it woke. A time at or past the end of the plan is followed by no present. Draw presents the
 *  picture at an alpha inside the tick and returns the time after it. The alpha comes from the
 *  picture time of the cadence, which is told of the tick picture once and of each wake up once.
 *  Each present is timed from the slot of the one before, so the cost of a draw and a late wake do
 *  not add up, and a host that falls behind makes up one present at most. A cap of
 *  MOTECH_FRAME_LIMIT_UNCAPPED presents back to back until the wait or the room of the tick ends.
 *  Returns the count of presents. */
int present_between(const IdleSchedule &plan, Cadence &cadence,
                    const std::function<uint64_t(uint64_t until_ns)> &wait,
                    const std::function<uint64_t(double alpha)> &draw);

/** The shows a pacer measures before it forgets the oldest one. */
inline constexpr size_t kPaceWindow = 64;
/** One in this many of the measured costs may be a hiccup of the host, which no plan leaves room
 *  for. Otherwise one hiccup would hold every picture back for the whole window. */
inline constexpr size_t kPaceHiccupShare = 32;
/** The time a pacer leaves between the end of the drawing and the refresh. It grows by one step
 * when as many drawings in a row as there are strikes kept the margin and missed their refresh, and
 * it gives a step back after a calm run. One miss alone is a stall of the host. */
inline constexpr uint64_t kPaceMarginNs = 2000000;
inline constexpr uint64_t kPaceStepNs = 1000000;
inline constexpr uint32_t kPaceCalmShows = 3600;
inline constexpr uint32_t kPaceStrikes = 3;
/** The part, as a divisor, that a late end of a show moves the expected refreshes by. */
inline constexpr uint64_t kPaceLateDivisor = 8;
/** The most periods over which the refreshes are expected to keep their grid. */
inline constexpr uint64_t kPaceGridPeriods = 8;

/** The last durations of one kind of work, in a fixed array. */
class RecentCosts {
  public:
    /** Keeps a duration in place of the oldest one. */
    void add(uint64_t ns);
    /** The longest duration kept without the share of the hiccups, zero before the first. */
    uint64_t usual_longest() const;
    /** The shortest duration kept, zero before the first. */
    uint64_t shortest() const;

  private:
    std::array<uint64_t, kPaceWindow> ns_{};
    size_t count_ = 0, next_ = 0;
};

/**
 * Keeps a finished picture from waiting for the display. A show that waits for the refresh holds
 * its picture for the rest of that refresh, so the pacer puts the take of the next picture as late
 * as the measured work allows. It also gives the producer one turn for each picture taken, timed so
 * that an extra picture is done just before its take. No picture is then made that nobody sees.
 * Without a period a show never waits, so a picture is taken at once. The owner guards it.
 */
class PresentPacer {
  public:
    /** Sets the refresh period of a display whose shows wait for it, zero for shows that do not. A
     *  new period forgets what was measured. */
    void set_period(uint64_t period_ns);
    /** Tells when to take the picture that waits. It is never before now. */
    uint64_t take_at(uint64_t now_ns);
    /** A picture was taken. The next turn is open. */
    void taken(uint64_t now_ns);
    /** The picture taken last was drawn at ready_ns, and its show ended at screen_ns. */
    void shown(uint64_t ready_ns, uint64_t screen_ns);
    /** The picture taken last had nothing to show. */
    void skipped();
    /** Tells when the producer may begin an extra picture. Nothing while its last one waits, or
     *  while the show runs that the time depends on. */
    std::optional<uint64_t> turn_at() const;
    /** The producer begins the picture of its turn. */
    void begin_turn(uint64_t began_ns);
    /** A picture was handed over, which ends the turn that was begun. */
    void handed_over(uint64_t now_ns);

  private:
    /** When the picture for the next refresh has to be taken, zero when nothing tells. */
    uint64_t deadline_ns() const;
    /** Learns from a picture that was taken before the refresh it aimed for. */
    void learn(uint64_t ready_ns, uint64_t screen_ns);
    /** Places the refreshes by the end of a show. A late end moves them by a part only, since a
     *  thread can wake late but never before the refresh. */
    void place_refresh(uint64_t screen_ns);

    uint64_t period_ns_ = 0, margin_ns_ = kPaceMarginNs;
    uint64_t refresh_ns_ = 0; /**< The refresh the last show ended with, zero before one. */
    uint64_t planned_ns_ = 0; /**< The take a picture waits for, zero for none. */
    uint64_t started_ns_ = 0; /**< When the work on the last taken picture was due. */
    uint64_t aim_ns_ = 0;     /**< The refresh that picture aimed for, zero for none. */
    uint64_t began_ns_ = 0;   /**< When the producer began its turn, zero outside of one. */
    uint32_t calm_ = 0;       /**< The timed shows since the last miss. */
    uint32_t strikes_ = 0;    /**< The misses in a row that kept the margin. */
    bool showing_ = false, open_ = true;
    RecentCosts work_, made_;
};

/** Tells how long a menu waits for a window event before it redraws, in whole milliseconds, one
 *  guest field rounded up. */
int menu_event_wait_ms();

/** Gives the host time to wait after a menu frame that began at frame_start_ns so menu frames run
 *  one period apart. */
uint64_t menu_wait_ns(uint64_t frame_start_ns, uint64_t now_ns, uint64_t period_ns);

/** The gameplay frame cap over the guest fields. Call due once per field. A cap at or above the
 *  field rate shows every field, a cap that is a whole number of fields shows every Nth one, and
 *  any other cap follows the MoTech frame pacer. */
class Pacer {
    uint64_t last_ns = 0, field_ns = 0;
    uint32_t cap = 0;
    int every = 0, counted = 0;
    MoTechFramePacer grid{};

    /** Restarts the cadence for a new cap. */
    void retarget(uint64_t now_ns, uint32_t cap_mhz);
    /** Learns the field interval from the spacing of the calls. */
    void learn_field(uint64_t now_ns, uint64_t period);
    /** Tells how many whole fields one cap period spans, zero when it is not a whole number. */
    int whole_fields(uint64_t period) const;
    /** Shows every Nth field and tells whether this one is shown. */
    bool step_fields(int fields);

  public:
    /** Tells whether the field at now_ns is shown under a cap of cap_mhz millihertz. A cap of zero
     *  never skips a field. */
    bool due(uint64_t now_ns, uint32_t cap_mhz);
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
