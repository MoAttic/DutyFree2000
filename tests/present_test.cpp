// SPDX-License-Identifier: GPL-3.0-or-later
// The hardware present seam: placement, filter and brightness are GPU parameters, an overlay is the
// only case that still composes pixels on the CPU, and desktop and Android fit the output the same
// way.
#include "dfs_check.h"
#include "fakes/fake_gpu.h"
#include "renderer/r_public.h"
#include "sys/sys_presenter.h"
#include "ui/ui_options.h"
#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <deque>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <utility>
#ifdef SIGUSR1
#include <unistd.h>
#endif

using namespace dfs;

static bool same(sys::Rect a, sys::Rect b) {
    return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
}

namespace {
constexpr auto kSleep = std::chrono::milliseconds(300);
constexpr uint64_t kNsPerSecond = 1'000'000'000;

/** A presenter whose every show takes 300 ms, as a blocked swap does. */
class SlowDevice final : public sys::PresentDevice {
  public:
    SlowDevice(test::FakeGpu &fake, std::atomic<int> &entered, std::atomic<int> &height,
               std::vector<sys::Size> &outputs)
        : fake_(fake), entered_(entered), height_(height), outputs_(outputs) {}
    const MoTechGpuApi &api() override {
        return fake_.api();
    }
    void show(const sys::GpuDisplay &display, sys::Size output, sys::Presentation placement,
              const sys::OverlayFrame *overlay) override {
        ++entered_;
        std::this_thread::sleep_for(kSleep);
        outputs_.push_back(output);
        sys::gpu_show(api(), display, output, placement, overlay);
        height_ = output.h;
    }
    void finish() override {}

  private:
    test::FakeGpu &fake_;
    std::atomic<int> &entered_;
    std::atomic<int> &height_; /**< The output height of the last finished show. */
    std::vector<sys::Size> &outputs_;
};

sys::PresenterThread *g_thread = nullptr;
void wake() {
    g_thread->wake();
}

/** The guest hands frames to a presenter that sleeps 300 ms in every show. No hand over and no
 *  enqueue waits for it, at 984 Hz and at 37 Hz, and the newest frame is the one shown next. */
void a_slow_presenter_never_stalls_the_guest() {
    test::FakeGpu fake;
    std::atomic<int> entered{0}, height{0};
    std::vector<sys::Size> outputs;
    sys::PresenterThread thread(
        [&] { return std::make_unique<SlowDevice>(fake, entered, height, outputs); });
    g_thread = &thread;
    sys::set_gpu_enqueue_hook(wake);
    constexpr uint32_t kTarget = 1;
    sys::GpuList make;
    make.create_target(kTarget, {640, 448}, false);
    MoTechGpuPassCommand first{};
    first.color = kTarget;
    make.pass(first, {});
    sys::gpu_enqueue(std::move(make));
    sys::GpuDisplay display;
    display.target = kTarget;
    display.source = {0, 0, 640, 448};
    thread.submit(display, {1337, 777}, {}, nullptr);
    while (entered == 0)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));

    const sys::Size sizes[] = {{20000, 10984}, {1337, 777}, {419, 1999}};
    uint64_t worst = 0;
    size_t frames = 0;
    const uint64_t start = sys::monotonic_ns();
    for (const auto &[hz, count] : {std::pair{984, 60}, std::pair{37, 4}}) {
        for (int i = 0; i < count; ++i, ++frames) {
            const uint64_t before = sys::monotonic_ns();
            sys::GpuList list;
            MoTechGpuPassCommand pass{};
            pass.color = kTarget;
            list.pass(pass, {});
            sys::gpu_enqueue(std::move(list));
            thread.submit(display, sizes[frames % 3], {}, nullptr);
            worst = std::max(worst, sys::monotonic_ns() - before);
            std::this_thread::sleep_for(std::chrono::nanoseconds(kNsPerSecond / uint64_t(hz)));
        }
    }
    const uint64_t took = sys::monotonic_ns() - start;
    const uint64_t shown_meanwhile = thread.shown();
    constexpr int kLastHeight = 999; // no size of the loop has it
    thread.submit(display, {421, kLastHeight}, {}, nullptr);
    while (height != kLastHeight || sys::gpu_pending() > 0)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    sys::set_gpu_enqueue_hook(nullptr);
    thread.stop();
    CHECK(worst < 50'000'000);
    CHECK(outputs.size() >= 2 && outputs.size() < frames);
    CHECK(outputs.front().w == 1337 && outputs.back().w == 421 && outputs.back().h == 999);
    CHECK(fake.shows().size() == outputs.size());
    CHECK(thread.frames().frames() == outputs.size() && thread.frames().spikes() >= 1);
    std::printf("slow presenter: %zu frames in %.1f ms, worst hand over %.3f ms, shown meanwhile "
                "%llu\n",
                frames, double(took) / 1e6, double(worst) / 1e6,
                static_cast<unsigned long long>(shown_meanwhile));
}

/** A device that notes how many passes had been replayed at each show, and can hold a show back.
 */
class GatedDevice final : public sys::PresentDevice {
  public:
    GatedDevice(test::FakeGpu &fake, std::atomic<bool> &hold, std::atomic<int> &entered,
                std::vector<size_t> &passes)
        : fake_(fake), hold_(hold), entered_(entered), passes_(passes) {}
    const MoTechGpuApi &api() override {
        return fake_.api();
    }
    void show(const sys::GpuDisplay &display, sys::Size output, sys::Presentation placement,
              const sys::OverlayFrame *overlay) override {
        passes_.push_back(fake_.of(MOTECH_GPU_PASS).size());
        ++entered_;
        while (hold_)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        sys::gpu_show(api(), display, output, placement, overlay);
    }
    void finish() override {}

  private:
    test::FakeGpu &fake_;
    std::atomic<bool> &hold_;
    std::atomic<int> &entered_;
    std::vector<size_t> &passes_;
};

/** The refresh of the modelled display and the swaps its driver holds before a swap waits. */
constexpr uint64_t kRefreshNs = 10'000'000;
constexpr size_t kChainDepth = 3;

/** A swap chain in front of a display that puts one queued picture on screen at each refresh, as a
 *  driver does with VSync. */
struct SwapChain {
    std::deque<uint64_t> flips;      /**< When the queued pictures reach the screen. */
    uint64_t last = 0;               /**< The flip time of the newest picture. */
    size_t deepest = 0;              /**< The most pictures queued at once. */
    std::vector<uint64_t> on_screen; /**< By picture number, zero for one never shown. */
};

/** A device over a swap chain. With drain off its finish returns at once, which leaves the queue to
 *  the driver. With drain on it waits for the chain to empty, as glFinish does after a swap. */
class SwapDevice final : public sys::PresentDevice {
  public:
    SwapDevice(test::FakeGpu &fake, SwapChain &chain, bool drain)
        : fake_(fake), chain_(chain), drain_(drain) {}
    const MoTechGpuApi &api() override {
        return fake_.api();
    }
    void show(const sys::GpuDisplay &display, sys::Size output, sys::Presentation placement,
              const sys::OverlayFrame *overlay) override {
        sys::gpu_show(api(), display, output, placement, overlay);
        uint64_t now = sys::monotonic_ns();
        while (!chain_.flips.empty() && chain_.flips.front() <= now)
            chain_.flips.pop_front();
        if (chain_.flips.size() == kChainDepth) {
            sys::sleep_until(chain_.flips.front());
            chain_.flips.pop_front();
            now = sys::monotonic_ns();
        }
        chain_.last = std::max((now / kRefreshNs + 1) * kRefreshNs, chain_.last + kRefreshNs);
        chain_.flips.push_back(chain_.last);
        chain_.deepest = std::max(chain_.deepest, chain_.flips.size());
        chain_.on_screen[size_t(output.w)] = chain_.last;
    }
    void finish() override {
        if (drain_ && !chain_.flips.empty())
            sys::sleep_until(chain_.flips.back());
    }

  private:
    test::FakeGpu &fake_;
    SwapChain &chain_;
    bool drain_;
};

/** What one run over the swap chain measured. */
struct SwapRun {
    size_t deepest = 0;
    uint64_t p50 = 0, p99 = 0; /**< Hand over to screen. */
    size_t shown = 0, aged = 0;
};

/** Hands over pictures at one period and measures how old each one is when it reaches the screen.
 */
SwapRun run_swap_chain(bool drain, uint64_t producer_ns) {
    constexpr int kPictures = 40;
    test::FakeGpu fake;
    SwapChain chain;
    chain.on_screen.assign(kPictures + 1, 0);
    std::vector<uint64_t> submitted(kPictures + 1, 0);
    sys::PresenterThread thread([&] { return std::make_unique<SwapDevice>(fake, chain, drain); });
    const sys::OverlayFrame overlay{};
    uint64_t next = sys::monotonic_ns();
    for (int i = 1; i <= kPictures; ++i) {
        sys::sleep_until(next += producer_ns);
        sys::g_input_polled_ns.store(sys::monotonic_ns());
        submitted[size_t(i)] = sys::monotonic_ns();
        thread.submit({}, {i, 1}, {}, &overlay);
    }
    // The first call may join the show at hand, the second runs after the last picture.
    thread.call([] {});
    thread.call([] {});
    const sys::FrameRing frames = thread.frames();
    thread.stop();

    SwapRun out;
    out.deepest = chain.deepest;
    std::vector<uint64_t> ages;
    for (size_t i = 1; i <= kPictures; ++i) {
        if (chain.on_screen[i])
            ages.push_back(chain.on_screen[i] - submitted[i]);
    }
    for (size_t i = 0; i < frames.size(); ++i)
        out.aged += frames.at(i).input_age_ns.has_value();
    out.shown = frames.size();
    const sys::FrameStats stats = sys::frame_stats(std::move(ages));
    out.p50 = stats.p50;
    out.p99 = stats.p99;
    return out;
}

/** A producer faster than the display fills a swap chain that nobody drains, and each picture then
 *  waits behind the queued ones. Draining after every swap holds one picture and takes the newest.
 *  A producer at the display rate is printed for comparison. */
void draining_the_swap_removes_the_queued_frames() {
    SwapRun fast_before, fast_after;
    for (const uint64_t producer : {kRefreshNs / 2, kRefreshNs}) {
        const SwapRun before = run_swap_chain(false, producer);
        const SwapRun after = run_swap_chain(true, producer);
        for (const auto &[name, run] : {std::pair{"queued", before}, std::pair{"drained", after}}) {
            std::printf("swap chain: producer_ms=%.1f refresh_ms=%.1f %s depth=%zu shown=%zu "
                        "submit_to_screen_ms p50=%.3f p99=%.3f\n",
                        double(producer) / 1e6, double(kRefreshNs) / 1e6, name, run.deepest,
                        run.shown, double(run.p50) / 1e6, double(run.p99) / 1e6);
        }
        CHECK(after.deepest == 1);
        CHECK(after.shown > 0 && after.aged == after.shown);
        if (producer < kRefreshNs) {
            fast_before = before;
            fast_after = after;
        }
    }
    CHECK(fast_before.deepest == kChainDepth);
    CHECK(fast_before.p50 > fast_after.p50 + kRefreshNs);
}

/** Queues the making or dropping of a target. */
void enqueue_target(uint32_t name, bool make) {
    sys::GpuList list;
    if (make)
        list.create_target(name, {640, 448}, false);
    else
        list.destroy_target(name);
    sys::gpu_enqueue(std::move(list));
}

/** Queues one pass into a target. */
void enqueue_pass(uint32_t name) {
    sys::GpuList list;
    MoTechGpuPassCommand pass{};
    pass.color = name;
    list.pass(pass, {});
    sys::gpu_enqueue(std::move(list));
}

/** Waits until what was handed over before is replayed and shown. The first call may run in the
 *  round that takes the frame, so the second proves that round is over. */
void settle(sys::PresenterThread &thread) {
    thread.call([] {});
    thread.call([] {});
}

sys::GpuDisplay display_of(uint32_t target) {
    sys::GpuDisplay display;
    display.target = target;
    display.source = {0, 0, 640, 448};
    return display;
}

/** A display that would come out black is never swapped, at any output and rate: a target no list
 *  has drawn, as after a GS reset, a dropped one, or none at all. */
void black_frames_are_never_shown() {
    test::FakeGpu fake;
    std::atomic<bool> hold{false};
    std::atomic<int> entered{0};
    std::vector<size_t> passes;
    sys::PresenterThread thread(
        [&] { return std::make_unique<GatedDevice>(fake, hold, entered, passes); });
    const sys::Size sizes[] = {{20000, 10984}, {1337, 777}, {419, 1999}};
    const auto hand = [&](const sys::GpuDisplay &display, size_t i) {
        thread.submit(display, sizes[i % 3], {}, nullptr);
        settle(thread);
    };
    uint32_t live = 100;
    enqueue_target(live, true);
    hand(display_of(live), 0);
    CHECK(thread.shown() == 0);
    enqueue_pass(live);
    hand(display_of(live), 0);
    CHECK(thread.shown() == 1);

    size_t i = 0;
    for (const auto &[hz, count] : {std::pair{984, 30}, std::pair{37, 6}}) {
        for (int n = 0; n < count; ++n, ++i) {
            const uint64_t before = thread.shown();
            const uint32_t next = live + 1;
            enqueue_target(next, true);
            hand(display_of(next), i);
            hand(display_of(MOTECH_GPU_NO_NAME), i);
            enqueue_target(live, false);
            hand(display_of(live), i);
            CHECK(thread.shown() == before);
            enqueue_pass(next);
            hand(display_of(next), i);
            CHECK(thread.shown() == before + 1);
            live = next;
            std::this_thread::sleep_for(std::chrono::nanoseconds(kNsPerSecond / uint64_t(hz)));
        }
    }
    thread.stop();
    CHECK(fake.shows().size() == i + 1);
    for (const auto &shown : fake.shows())
        CHECK(shown.show.target != MOTECH_GPU_NO_NAME);
}

/** A list queued after a frame was handed over, which may clear its target, waits until that frame
 *  is on screen, even when the presenter was stuck in a show meanwhile. */
void later_lists_wait_for_the_frame() {
    test::FakeGpu fake;
    std::atomic<bool> hold{true};
    std::atomic<int> entered{0};
    std::vector<size_t> passes;
    sys::PresenterThread thread(
        [&] { return std::make_unique<GatedDevice>(fake, hold, entered, passes); });
    g_thread = &thread;
    sys::set_gpu_enqueue_hook(wake);
    constexpr uint32_t kShown = 500;
    enqueue_target(kShown, true);
    enqueue_pass(kShown);
    thread.submit(display_of(kShown), {1337, 777}, {}, nullptr);
    while (entered == 0)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    enqueue_pass(kShown); // the picture of the next frame
    thread.submit(display_of(kShown), {419, 1999}, {}, nullptr);
    enqueue_pass(kShown); // the clear of the one after
    hold = false;
    settle(thread);
    sys::set_gpu_enqueue_hook(nullptr);
    thread.stop();
    CHECK(passes.size() == 2);
    CHECK(passes[1] == passes[0] + 1);
    CHECK(sys::gpu_pending() == 0);
}

#ifdef SIGUSR1
/** Bursts of the report signal while frames are presented only set the flag: no call of the device
 *  fails, the process lives and the presenter thread never takes the signal. */
void report_signal_bursts_leave_the_presenter_alone() {
    CHECK(sys::install_report_signal());
    test::FakeGpu fake;
    std::atomic<bool> hold{false};
    std::atomic<int> entered{0};
    std::vector<size_t> passes;
    sys::PresenterThread thread(
        [&] { return std::make_unique<GatedDevice>(fake, hold, entered, passes); });
    bool blocked = false;
    thread.call([&] {
        sigset_t mask;
        blocked = pthread_sigmask(SIG_BLOCK, nullptr, &mask) == 0 && sigismember(&mask, SIGUSR1);
    });
    CHECK(blocked);
    constexpr uint32_t kShown = 600;
    enqueue_target(kShown, true);
    enqueue_pass(kShown);
    constexpr int kFrames = 50, kBurst = 100;
    for (int i = 0; i < kFrames; ++i) {
        thread.submit(display_of(kShown), {1337, 777}, {}, nullptr);
        for (int n = 0; n < kBurst; ++n)
            CHECK(kill(getpid(), SIGUSR1) == 0);
        CHECK(raise(SIGUSR1) == 0);
        CHECK(sys::take_report_request());
    }
    settle(thread);
    thread.stop();
    (void)sys::take_report_request();
    CHECK(!sys::take_report_request());
    CHECK(thread.shown() >= 1 && fake.shows().size() == thread.shown());
}
#endif

/** A call runs on the presenter thread, and a device that will not open is told to the caller. */
void calls_and_refusals() {
    test::FakeGpu fake;
    std::atomic<int> entered{0}, height{0};
    std::vector<sys::Size> outputs;
    sys::PresenterThread thread(
        [&] { return std::make_unique<SlowDevice>(fake, entered, height, outputs); });
    std::thread::id ran;
    thread.call([&] { ran = std::this_thread::get_id(); });
    CHECK(ran != std::thread::id{} && ran != std::this_thread::get_id());
    thread.stop();
    bool told = false;
    try {
        sys::PresenterThread broken(
            []() -> std::unique_ptr<sys::PresentDevice> { throw std::runtime_error("no device"); });
    } catch (const std::runtime_error &e) {
        told = std::string_view(e.what()) == "no device";
    }
    CHECK(told);
}

/** A desktop asks for OpenGL 3.3 first, falls back to ES 3.0, and tries nothing after a success. */
void the_desktop_prefers_opengl_with_timer_queries() {
    using Tried = std::vector<MoTechGlProfile>;
    const auto pick = [](bool core, bool es, Tried &tried) {
        return sys::open_desktop_profile([&](MoTechGlProfile profile) {
            tried.push_back(profile);
            return profile == MOTECH_GL_CORE_33 ? core : es;
        });
    };
    Tried both, fallback, neither;
    CHECK(pick(true, true, both) == MOTECH_GL_CORE_33);
    CHECK(both == Tried{MOTECH_GL_CORE_33});
    CHECK(pick(false, true, fallback) == MOTECH_GL_ES_30);
    CHECK((fallback == Tried{MOTECH_GL_CORE_33, MOTECH_GL_ES_30}));
    CHECK(!pick(false, false, neither));
    CHECK(neither.size() == 2);
}

/** The startup line names the context and the driver, and only a device without a timer is said to
 *  have none. A device that has not finished a show yet has one. */
void the_startup_line_tells_the_context_and_the_timer() {
    test::FakeGpu fake;
    MoTechGpuApi device = fake.api();
    device.gpu_time = [](void *, uint64_t *) -> int { return MOTECH_ERR_UNSUPPORTED; };
    CHECK(!sys::gpu_timer_available(device));
    device.gpu_time = [](void *, uint64_t *) -> int { return MOTECH_ERR_NOT_FOUND; };
    CHECK(sys::gpu_timer_available(device));
    device.gpu_time = [](void *, uint64_t *) -> int { return MOTECH_OK; };
    CHECK(sys::gpu_timer_available(device));

    sys::GlContextReport report{MOTECH_GL_CORE_33, "4.6.0 NVIDIA 1.2", "Example GPU/PCIe",
                                "NVIDIA Corporation", true};
    CHECK(sys::gl_context_line(report) ==
          "video: asked=\"OpenGL 3.3 core\" version=\"4.6.0 NVIDIA 1.2\" "
          "renderer=\"Example GPU/PCIe\" vendor=\"NVIDIA Corporation\" gpu_timer=available\n");
    report = {MOTECH_GL_ES_30, "OpenGL ES 3.2", nullptr, nullptr, false};
    CHECK(sys::gl_context_line(report) ==
          "video: asked=\"OpenGL ES 3.0\" version=\"OpenGL ES 3.2\" renderer=unknown "
          "vendor=unknown gpu_timer=unavailable\n");
}
} // namespace

static int test_main() {
    a_slow_presenter_never_stalls_the_guest();
    draining_the_swap_removes_the_queued_frames();
    calls_and_refusals();
    the_desktop_prefers_opengl_with_timer_queries();
    the_startup_line_tells_the_context_and_the_timer();
    black_frames_are_never_shown();
    later_lists_wait_for_the_frame();
#ifdef SIGUSR1
    report_signal_bursts_leave_the_presenter_alone();
#endif
    // The fit is the whole output, or the largest 16 by 9 area centered in it.
    assert(same(sys::fit_output({800, 600}, false), {0, 0, 800, 600}));
    assert(same(sys::fit_output({800, 600}, true), {0, 75, 800, 450}));
    // Ultrawide up to 32 by 9 fills the output, so the game widens its view to the same shape.
    assert(same(sys::fit_output({2560, 1080}, true), {0, 0, 2560, 1080}));
    assert(same(sys::fit_output({1920, 1080}, true), {0, 0, 1920, 1080}));
    assert(same(sys::fit_output({-10, 0}, true), {0, 0, 0, 0}));
    // Past 32 by 9 the area pillarboxes. No upper size: a very large output still fits without a
    // fixed table.
    assert(same(sys::fit_output({16384, 4096}, true), {(16384 - 14563) / 2, 0, 14563, 4096}));

    // Outputs no display has: a wall, an odd window and a tall strip.
    assert(same(sys::fit_output({20000, 10984}, true), {0, 0, 20000, 10984}));
    assert(same(sys::fit_output({20000, 11984}, true), {0, 367, 20000, 11250}));
    assert(same(sys::fit_output({1337, 777}, true), {0, 12, 1337, 752}));
    assert(same(sys::fit_output({419, 1999}, true), {0, 882, 419, 235}));
    assert(same(sys::fit_output({419, 1999}, false), {0, 0, 419, 1999}));
    // Every 16 by 9 height comes out whole, whatever the float division rounds to.
    for (int k = 1; k < 1300; ++k)
        assert(same(sys::fit_output({16 * k, 16 * k}, true),
                    {0, (16 * k - 9 * k) / 2, 16 * k, 9 * k}));

    // The game widens its view by the placed area over 4 by 3: none with Widescreen off, 4/3 at 16
    // by 9, more above.
    assert(sys::view_aspect_scale({1920, 1080}, false) == 1.0f);
    assert(sys::view_aspect_scale({800, 600}, true) > 1.33f &&
           sys::view_aspect_scale({800, 600}, true) < 1.34f);
    assert(sys::view_aspect_scale({2560, 1080}, true) > 1.77f &&
           sys::view_aspect_scale({2560, 1080}, true) < 1.78f);
    assert(sys::view_aspect_scale({1080, 2400}, true) > 1.33f &&
           sys::view_aspect_scale({1080, 2400}, true) < 1.34f);

    // The desktop layout and the Android presentation place a frame the same way.
    TsOptions options;
    for (bool wide : {false, true}) {
        options.widescreen = wide;
        for (sys::Size out : {sys::Size{640, 480}, {1280, 720}, {3440, 1440}, {1080, 2400}})
            assert(same(renderer::layout({640, 448}, out, options).destination,
                        sys::fit_output(out, wide)));
    }

    // Presentation holds only what the GPU needs.
    options = {};
    auto p = renderer::presentation(options);
    assert(!p.widescreen && !p.linear && p.brightness == 255);
    options.widescreen = true;
    options.filter = 1;
    options.brightness = 50;
    p = renderer::presentation(options);
    assert(p.widescreen && p.linear && p.brightness == 127);
    options.brightness = 0;
    assert(renderer::presentation(options).brightness == 0);
    options.brightness = 500;
    assert(renderer::presentation(options).brightness == 255);
    options.brightness = -4;
    assert(renderer::presentation(options).brightness == 0);
    options.filter = 0;
    assert(!renderer::presentation(options).linear);
    options.brightness = 80;
    assert(renderer::presentation(options).brightness ==
           renderer::layout({640, 448}, {800, 600}, options).brightness);
    assert((sys::Presentation{} == sys::Presentation{false, false, 255}));

    // Render Scale is the internal resolution of the GS targets. By itself it gives a field of 224
    // rows one target row for each row of the picture in the window, whatever the window.
    options = {};
    constexpr int kFieldRows = 224;
    for (sys::Size out : {sys::Size{1337, 777}, {419, 1999}, {20000, 10984}}) {
        const sys::Scale scale = renderer::target_scale(options, out, kFieldRows);
        assert(scale.edge(kFieldRows) == out.h);
        options.widescreen = true;
        const sys::Scale fitted = renderer::target_scale(options, out, kFieldRows);
        assert(fitted.edge(kFieldRows) == sys::fit_output(out, true).h);
        options.widescreen = false;
    }
    assert(renderer::target_scale(options, {0, 0}, kFieldRows) == sys::Scale{});
    assert(renderer::target_scale(options, {640, 480}, 0) == sys::Scale{});
    // A percent has no highest value, and one under the lowest is the lowest.
    for (int percent : {50, 100, 150, 200, 900, 5000}) {
        options.render_scale = percent;
        assert(renderer::target_scale(options, {640, 480}, kFieldRows) ==
               sys::percent_scale(percent));
    }
    options.render_scale = 10;
    assert(renderer::target_scale(options, {640, 480}, kFieldRows) ==
           sys::percent_scale(sys::kRenderScaleMinPercent));

    // Neighbors share an edge, every pixel has the owner whose edges hold it, and the center of a
    // GS pixel lies in a pixel it owns as long as the scale does not shrink.
    for (sys::Scale scale :
         {sys::Scale{1, 1}, {3, 2}, {777, 448}, {777, 224}, {1999, 224}, {10984, 224}, {1, 2}}) {
        int64_t from = scale.edge(0);
        assert(from == 0);
        for (int gs = 0; gs < 224; ++gs) {
            const int64_t to = scale.edge(gs + 1);
            assert(to >= from);
            for (int64_t pixel = from; pixel < to; ++pixel)
                assert(scale.owner(int(pixel)) == gs);
            assert(!(scale.num >= scale.den) ||
                   (scale.center(gs) >= from && scale.center(gs) < to));
            from = to;
        }
    }
    // The device limits the longer side, and a scale that fits stays as it is.
    assert((sys::fit_scale({2, 1}, {640, 448}, 16384) == sys::Scale{2, 1}));
    const sys::Scale fitted = sys::fit_scale({10984, 224}, {640, 224}, 16384);
    assert(fitted.edge(640) == 16384 && fitted.edge(224) == 5734);

    // A frame is a named target with pixels in its source and its size, and nothing else.
    renderer::Frame frame{};
    assert(!frame.valid());
    frame.display.target = 3;
    frame.display.source = {0, 0, 640, 448};
    frame.size = {640, 448};
    assert(frame.valid());
    frame.size = {0, 448};
    assert(!frame.valid());
    frame.size = {640, 448};
    frame.display.source.h = 0;
    assert(!frame.valid());
    frame.display.source.h = 448;
    frame.display.target = MOTECH_GPU_NO_NAME;
    assert(!frame.valid());

    // Only a menu or the frame counter in gameplay needs pixels composed on the CPU.
    using renderer::Overlay;
    assert(renderer::overlay(false, false, true) == Overlay::None);
    assert(renderer::overlay(false, true, false) == Overlay::None);
    assert(renderer::overlay(false, true, true) == Overlay::Fps);
    assert(renderer::overlay(true, false, false) == Overlay::Menu);
    std::printf("present ok\n");
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
