// SPDX-License-Identifier: GPL-3.0-or-later
// How long a picture waits for the display. The pacer runs on a fake clock before a fake display,
// and the presenter thread runs before a modelled display that waits like a VSync swap. The model
// prints its latency with and without the pacing. No number here comes from a real display.
#include "dfs_check.h"
#include "sys/sys_frame.h"
#include "sys/sys_gpu.h"
#include "sys/sys_presenter.h"
#include "sys/sys_time.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

using namespace dfs;

namespace {
constexpr uint64_t kUs = 1000, kMs = 1000000;
constexpr uint32_t k60 = 60000, k120 = 120000, k144 = 144000;

/** A display and the costs of a picture, in nanoseconds. */
struct Model {
    uint32_t refresh_mhz = k60;
    uint64_t make_ns = kMs; /**< What the producer spends on a picture. */
    uint64_t work_ns = kMs; /**< What the presenter spends on it. */
    int hiccup_every = 0;   /**< The pictures from one hiccup of the host to the next. */
    uint64_t latch_ns = 0;  /**< How long before the refresh the display closes. */
    uint64_t period() const {
        return sys::cap_period_ns(refresh_mhz);
    }
};

/** What a run of pictures on the fake clock came to. */
struct Steady {
    uint64_t worst_ns =
        0;        /**< The oldest picture of the second half, from its start to the screen. */
    int late = 0; /**< The refreshes without a new picture in the whole run. */
    std::vector<uint64_t> age_ns; /**< The ages of the second half. */
    int late_at_end = 0;          /**< Those of the second half. */
};

/** Runs pictures through a pacer. Each one is made in the turn it was given. */
Steady steady(const Model &model, bool paced, int pictures = 400) {
    sys::PresentPacer pacer;
    pacer.set_period(paced ? model.period() : 0);
    const uint64_t period = model.period();
    Steady out;
    uint64_t now = period, screen = period;
    for (int i = 0; i < pictures; ++i) {
        const std::optional<uint64_t> turn = pacer.turn_at();
        CHECK(turn.has_value());
        const uint64_t began = std::max(turn.value_or(now), now);
        pacer.begin_turn(began);
        CHECK(!pacer.turn_at()); // one picture for each take
        const uint64_t made = began + model.make_ns;
        pacer.handed_over(made);
        const uint64_t taken = pacer.take_at(made);
        CHECK(taken >= made);
        pacer.taken(taken);
        // The hiccups take turns: one while the picture is drawn, and one that ends its show late.
        const bool hiccup =
            model.hiccup_every != 0 && i % model.hiccup_every == model.hiccup_every - 1;
        const bool drawing = hiccup && i / model.hiccup_every % 2 == 0;
        const uint64_t drawn = taken + model.work_ns + (drawing ? 10 * kMs : 0);
        const uint64_t refresh = (drawn + model.latch_ns + period - 1) / period * period;
        const uint64_t ended = refresh + (hiccup && !drawing ? 5 * kMs : 0);
        pacer.shown(drawn, ended);
        const int missed = static_cast<int>((refresh - screen) / period) - 1;
        out.late += i > 0 ? missed : 0;
        if (i >= pictures / 2) {
            out.age_ns.push_back(refresh - began);
            out.worst_ns = std::max(out.worst_ns, refresh - began);
            out.late_at_end += missed;
        }
        screen = refresh;
        now = ended;
    }
    return out;
}

/** With a period the picture is made and taken just before its refresh, at any rate and cost that
 *  fits, and no refresh goes without one. Without a period it is taken at once and waits. */
void a_picture_is_taken_just_before_its_refresh() {
    for (const uint32_t refresh : {k60, k120, k144}) {
        for (const uint64_t work : {200 * kUs, kMs, 3 * kMs}) {
            const Model model{.refresh_mhz = refresh, .work_ns = work};
            const Steady paced = steady(model, true), at_once = steady(model, false);
            CHECK(paced.late == 0);
            CHECK(paced.worst_ns <= model.make_ns + work + sys::kPaceMarginNs + kUs);
            CHECK(at_once.worst_ns + kUs >= model.period());
        }
    }
}

/** A display that closes long before its refresh costs a few pictures, and then none. */
void the_margin_learns_when_the_display_closes() {
    for (const uint64_t latch : {3 * kMs, 5 * kMs}) {
        const Model model{.latch_ns = latch};
        const Steady run = steady(model, true);
        CHECK(run.late > 0 &&
              run.late <= static_cast<int>(sys::kPaceStrikes * latch / sys::kPaceStepNs));
        CHECK(run.late_at_end == 0);
        CHECK(run.worst_ns <= model.make_ns + model.work_ns + latch + sys::kPaceStepNs + kUs);
    }
}

/** A hiccup costs the refresh it falls on and at most the one after. It holds no later picture
 * back, so the usual picture stays as young over a long run as without one. */
void a_hiccup_holds_no_other_picture_back() {
    for (const uint32_t refresh : {k60, k120}) {
        constexpr int kPictures = 4000, kEvery = 50;
        const Model model{.refresh_mhz = refresh, .hiccup_every = kEvery};
        const Steady run = steady(model, true, kPictures);
        const sys::FrameStats age = sys::frame_stats(run.age_ns);
        CHECK(age.p50 <= model.make_ns + model.work_ns + 2 * sys::kPaceMarginNs);
        CHECK(run.late <= 2 * kPictures / kEvery);
    }
}

/** Work longer than a refresh is never held back on top of that. */
void slow_work_is_taken_at_once() {
    const Model model{.work_ns = 20 * kMs};
    sys::PresentPacer pacer;
    pacer.set_period(model.period());
    uint64_t now = kMs;
    for (int i = 0; i < 20; ++i) {
        CHECK(pacer.take_at(now) == now);
        pacer.taken(now);
        now += model.work_ns;
        pacer.shown(now, now);
    }
}

/** A picture that comes after the next refresh was due is taken at once, as a display with a
 *  variable refresh rate shows it at once. */
void a_late_picture_is_never_held() {
    const uint64_t period = sys::cap_period_ns(k60);
    sys::PresentPacer pacer;
    pacer.set_period(period);
    pacer.taken(kMs);
    pacer.shown(2 * kMs, 3 * kMs);
    CHECK(pacer.take_at(4 * kMs) == 3 * kMs + period - kMs - sys::kPaceMarginNs);
    const uint64_t late = 4 * kMs + period;
    CHECK(pacer.take_at(late) == late);
}

/** The turn: closed while its picture waits and, on a display that waits, while a show runs. A
 *  blank picture opens it, and a new period forgets what was measured. */
void the_turns_follow_the_takes() {
    const uint64_t period = sys::cap_period_ns(k120);
    sys::PresentPacer pacer;
    pacer.set_period(period);
    CHECK(pacer.turn_at() == std::optional<uint64_t>(0));
    pacer.begin_turn(kMs);
    CHECK(!pacer.turn_at());
    pacer.handed_over(2 * kMs);
    CHECK(!pacer.turn_at());
    pacer.taken(2 * kMs);
    CHECK(!pacer.turn_at());
    pacer.skipped();
    CHECK(pacer.turn_at().has_value());
    pacer.taken(2 * kMs);
    pacer.shown(3 * kMs, 4 * kMs);
    // One millisecond to make the picture, one to show it, and the margin.
    CHECK(pacer.turn_at() == 4 * kMs + period - 2 * kMs - sys::kPaceMarginNs);
    pacer.set_period(0);
    CHECK(pacer.take_at(5 * kMs) == 5 * kMs);
    pacer.taken(5 * kMs);
    CHECK(pacer.turn_at().has_value()); // the next picture is made while this one is shown
}

/** A capped plan shows nothing when the presenter gives no turn before the wait ends. */
void no_turn_makes_no_picture() {
    for (const uint32_t cap : {240000u, uint32_t(MOTECH_FRAME_LIMIT_UNCAPPED)}) {
        sys::Cadence cadence;
        int drawn = 0;
        const sys::IdleSchedule plan{12 * kMs, 0, sys::kNtscFieldNs, cap, kMs / 2};
        const int shown = sys::present_between(
            plan, cadence, [&](uint64_t) { return plan.until_ns; },
            [&](double) {
                ++drawn;
                return plan.until_ns;
            });
        CHECK(shown == 0 && drawn == 0);
    }
}

/** What the modelled display saw. The thread of the device writes it until the presenter stops. */
struct Seen {
    std::vector<uint64_t> age_ns;  /**< From the start of each shown picture to its refresh. */
    std::vector<uint64_t> refresh; /**< The number of the refresh each picture came at. */
    uint64_t lists = 0;
};

/** A device whose work takes time and whose swap waits for the refresh. Each list is the redraw of
 *  one picture. The display carries the time its picture was begun as its camera tick. */
class ModelDevice final : public sys::PresentDevice {
  public:
    ModelDevice(const Model &model, Seen &seen) : model_(model), seen_(seen) {
        api_.table = MOTECH_TABLE_HEADER(MoTechGpuApi);
        api_.self = this;
        api_.replay = [](void *self, const MoTechGpuList *) -> int {
            auto &device = *static_cast<ModelDevice *>(self);
            sys::sleep_for(device.model_.work_ns);
            ++device.seen_.lists;
            return MOTECH_OK;
        };
        api_.show = [](void *, const MoTechGpuShow *) -> int { return MOTECH_OK; };
        api_.limits = [](void *, MoTechGpuLimits *out) -> int {
            out->surface_side = out->output_side = 16384;
            return MOTECH_OK;
        };
        api_.gpu_time = [](void *, uint64_t *) -> int { return MOTECH_ERR_UNSUPPORTED; };
        api_.forget = [](void *) {};
        api_.error = [](void *) -> const char * { return "none"; };
    }
    const MoTechGpuApi &api() override {
        return api_;
    }
    uint64_t show(const sys::GpuDisplay &display, sys::Size, sys::Presentation,
                  const sys::OverlayFrame *) override {
        const uint64_t drawn = sys::monotonic_ns();
        const uint64_t refresh = (drawn / model_.period() + 1) * model_.period();
        sys::sleep_until(refresh);
        seen_.age_ns.push_back(refresh - display.view_tick);
        seen_.refresh.push_back(refresh / model_.period());
        return drawn;
    }
    void finish() override {}

  private:
    Model model_;
    Seen &seen_;
    MoTechGpuApi api_{};
};

/** How the producer and the presenter meet. */
enum class Pacing { None, Turns };

/** Makes extra pictures without a cap for a while and returns what the display saw. Without pacing
 *  the producer never waits and the presenter takes each picture at once. */
Seen run(const Model &model, Pacing pacing, uint64_t length_ns) {
    Seen seen;
    sys::PresenterThread thread([&] { return std::make_unique<ModelDevice>(model, seen); });
    sys::set_gpu_enqueue_hook(nullptr);
    thread.pace(pacing == Pacing::Turns ? model.period() : 0);
    constexpr uint32_t kTarget = 1;
    sys::GpuList make;
    make.create_target(kTarget, {64, 48}, false);
    sys::gpu_enqueue(std::move(make));
    const uint64_t end = sys::monotonic_ns() + length_ns;
    while (sys::monotonic_ns() < end) {
        if (pacing == Pacing::Turns && thread.await_turn(end) >= end) {
            break;
        }
        sys::GpuDisplay display;
        display.target = kTarget;
        display.source = {0, 0, 64, 48};
        display.view_tick = sys::monotonic_ns();
        sys::sleep_for(model.make_ns);
        sys::GpuList list;
        MoTechGpuPassCommand pass{};
        pass.color = kTarget;
        list.pass(pass, {});
        sys::gpu_enqueue(std::move(list));
        thread.submit(display, {64, 48}, {}, nullptr);
    }
    thread.stop();
    // What the producer queued past the last picture must not reach the next run.
    Seen rest;
    (void)sys::gpu_service(ModelDevice({.work_ns = 0}, rest).api());
    return seen;
}

/** The refreshes without a new picture after the first ones, in which the pacer has no measure yet.
 */
uint64_t late_refreshes(const Seen &seen) {
    constexpr size_t kSettled = 8;
    if (seen.refresh.size() <= kSettled) {
        return 0;
    }
    const uint64_t passed = seen.refresh.back() - seen.refresh[kSettled - 1];
    return passed - (seen.refresh.size() - kSettled);
}

/** Prints one line of the benchmark. */
void print(const char *name, const Model &model, const Seen &seen, const sys::FrameStats &age) {
    std::printf("present latency: %s refresh_hz=%u make_ms=%.1f draw_ms=%.1f pictures=%zu "
                "late=%llu redraws_per_picture=%.2f start_to_screen_ms p50=%.3f p99=%.3f\n",
                name, model.refresh_mhz / 1000, double(model.make_ns) / 1e6,
                double(model.work_ns) / 1e6, seen.age_ns.size(),
                static_cast<unsigned long long>(late_refreshes(seen)),
                double(seen.lists) / double(std::max<size_t>(seen.age_ns.size(), 1)),
                double(age.p50) / 1e6, double(age.p99) / 1e6);
}

/** The thread before the modelled display: the turns make the pictures younger, and the presenter
 *  replays about one redraw for each picture it shows. */
void turns_make_the_picture_younger(uint64_t length_ns) {
    const Model models[] = {{.refresh_mhz = k60, .work_ns = kMs / 2},
                            {.refresh_mhz = k60, .work_ns = 2 * kMs},
                            {.refresh_mhz = k120, .work_ns = kMs / 2}};
    for (const Model &model : models) {
        const Seen before = run(model, Pacing::None, length_ns);
        const Seen after = run(model, Pacing::Turns, length_ns);
        const sys::FrameStats old_age = sys::frame_stats(before.age_ns);
        const sys::FrameStats age = sys::frame_stats(after.age_ns);
        print("unpaced", model, before, old_age);
        print("paced", model, after, age);
        CHECK(!after.age_ns.empty() && age.p50 < old_age.p50);
        CHECK(after.lists <= after.age_ns.size() + 3); // the target, and a picture at the end
    }
}
} // namespace

/** With a number of milliseconds the program is the benchmark alone, over runs of that length. */
int main(int argc, char **argv) {
    if (argc > 1) {
        turns_make_the_picture_younger(std::strtoull(argv[1], nullptr, 10) * kMs);
        return test_finish();
    }
    test_begin();
    a_picture_is_taken_just_before_its_refresh();
    the_margin_learns_when_the_display_closes();
    a_hiccup_holds_no_other_picture_back();
    slow_work_is_taken_at_once();
    a_late_picture_is_never_held();
    the_turns_follow_the_takes();
    no_turn_makes_no_picture();
    turns_make_the_picture_younger(400 * kMs);
    return test_finish();
}
