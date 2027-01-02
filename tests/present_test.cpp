// SPDX-License-Identifier: GPL-3.0-or-later
// The hardware present seam: placement, filter and brightness are GPU parameters, an overlay is the
// only case that still composes pixels on the CPU, and desktop and Android fit the output the same
// way. The presenter thread runs against a recording device that gates hold, so no case sleeps.
#include "dfs_check.h"
#include "fakes/fake_gpu.h"
#include "renderer/r_public.h"
#include "sys/sys_presenter.h"
#include "ui/ui_options.h"
#include <atomic>
#include <cassert>
#include <csignal>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#ifdef SIGUSR1
#include <unistd.h>
#endif

using namespace dfs;

static bool same(sys::Rect a, sys::Rect b) {
    return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
}

namespace {
/** A place where the presenter thread waits until the test lets it on. */
class Gate {
  public:
    void hold() {
        held_ = true;
    }
    void release() {
        held_ = false;
        held_.notify_all();
    }
    /** The device thread notes its arrival and waits while the gate is held. */
    void pass() {
        ++arrived_;
        arrived_.notify_all();
        held_.wait(true);
    }
    /** Returns once the device thread has arrived count times. */
    void wait_arrivals(int count) {
        for (int seen = arrived_; seen < count; seen = arrived_) {
            arrived_.wait(seen);
        }
    }

  private:
    std::atomic<bool> held_{false};
    std::atomic<int> arrived_{0};
};

/** What the device was asked to do, read after the thread settled or stopped. */
struct Seen {
    Gate gate;
    std::string order;              /**< An s for every show, an f for every finish. */
    std::vector<sys::Size> outputs; /**< The output of every show. */
    std::vector<size_t> passes;     /**< The passes replayed before every show. */
};

/** A device over the recording GPU whose shows the gate can hold. */
class GatedDevice final : public sys::PresentDevice {
  public:
    GatedDevice(test::FakeGpu &fake, Seen &seen) : fake_(fake), seen_(seen) {}
    const MoTechGpuApi &api() override {
        return fake_.api();
    }
    uint64_t show(const sys::GpuDisplay &display, sys::Size output, sys::Presentation placement,
                  const sys::OverlayFrame *overlay) override {
        seen_.order += 's';
        seen_.outputs.push_back(output);
        seen_.passes.push_back(fake_.of(MOTECH_GPU_PASS).size());
        seen_.gate.pass();
        sys::gpu_show(api(), display, output, placement, overlay);
        return sys::monotonic_ns();
    }
    void finish() override {
        seen_.order += 'f';
    }

  private:
    test::FakeGpu &fake_;
    Seen &seen_;
};

/** Opens a presenter thread over a gated device. */
sys::PresenterThread::Open gated(test::FakeGpu &fake, Seen &seen) {
    return [&] { return std::make_unique<GatedDevice>(fake, seen); };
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

/** While a show is held the guest still hands over every frame and list. The newest frame is the
 *  one shown next, and only after the device finished the held one. */
void a_held_show_never_stalls_the_guest() {
    test::FakeGpu fake;
    Seen seen;
    sys::PresenterThread thread(gated(fake, seen));
    constexpr uint32_t kTarget = 1;
    enqueue_target(kTarget, true);
    enqueue_pass(kTarget);
    seen.gate.hold();
    sys::g_input_polled_ns.store(1);
    thread.submit(display_of(kTarget), {1337, 777}, {}, nullptr);
    seen.gate.wait_arrivals(1);
    const sys::Size sizes[] = {{20000, 10984}, {1337, 777}, {419, 1999}};
    for (size_t i = 0; i < 12; ++i) {
        enqueue_pass(kTarget);
        thread.submit(display_of(kTarget), sizes[i % 3], {}, nullptr);
    }
    thread.submit(display_of(kTarget), {421, 999}, {}, nullptr);
    CHECK(thread.shown() == 0);
    seen.gate.release();
    settle(thread);
    const sys::FrameRing frames = thread.frames();
    thread.stop();
    CHECK(seen.order == "sfsf");
    CHECK(seen.outputs.size() == 2 && seen.outputs.back().w == 421 && seen.outputs.back().h == 999);
    CHECK(fake.shows().size() == 2 && thread.shown() == 2);
    CHECK(frames.frames() == 2 && frames.at(0).input_age_ns && frames.at(1).input_age_ns);
}

/** A display that would come out black is never swapped, at any output: a target no list has
 *  drawn, as after a GS reset, a dropped one, or none at all. */
void black_frames_are_never_shown() {
    test::FakeGpu fake;
    Seen seen;
    sys::PresenterThread thread(gated(fake, seen));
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
    for (; i < 3; ++i) {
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
    Seen seen;
    sys::PresenterThread thread(gated(fake, seen));
    constexpr uint32_t kShown = 500;
    enqueue_target(kShown, true);
    enqueue_pass(kShown);
    seen.gate.hold();
    thread.submit(display_of(kShown), {1337, 777}, {}, nullptr);
    seen.gate.wait_arrivals(1);
    enqueue_pass(kShown); // the picture of the next frame
    thread.submit(display_of(kShown), {419, 1999}, {}, nullptr);
    enqueue_pass(kShown); // the clear of the one after
    seen.gate.release();
    settle(thread);
    thread.stop();
    CHECK(seen.passes.size() == 2);
    CHECK(seen.passes.size() == 2 && seen.passes[1] == seen.passes[0] + 1);
    CHECK(sys::gpu_pending() == 0);
}

/** The same holds for a frame handed over while the presenter is in a round that began without
 *  one. The call runs in such a round, between the look for a frame and the replay. */
void a_round_without_a_frame_runs_no_later_list() {
    test::FakeGpu fake;
    Seen seen;
    sys::PresenterThread thread(gated(fake, seen));
    constexpr uint32_t kShown = 510;
    enqueue_target(kShown, true);
    enqueue_pass(kShown);
    thread.call([&] {
        thread.submit(display_of(kShown), {1337, 777}, {}, nullptr);
        enqueue_pass(kShown); // the clear of the next frame
    });
    settle(thread);
    thread.stop();
    CHECK(seen.passes == std::vector<size_t>{1});
    CHECK(fake.of(MOTECH_GPU_PASS).size() == 2);
    CHECK(sys::gpu_pending() == 0);
}

#ifdef SIGUSR1
/** The report signal only sets the flag: no call of the device fails, the process lives and the
 *  presenter thread never takes the signal. */
void the_report_signal_leaves_the_presenter_alone() {
    CHECK(sys::install_report_signal());
    test::FakeGpu fake;
    Seen seen;
    sys::PresenterThread thread(gated(fake, seen));
    bool blocked = false;
    thread.call([&] {
        sigset_t mask;
        blocked = pthread_sigmask(SIG_BLOCK, nullptr, &mask) == 0 && sigismember(&mask, SIGUSR1);
    });
    CHECK(blocked);
    constexpr uint32_t kShown = 600;
    enqueue_target(kShown, true);
    enqueue_pass(kShown);
    thread.submit(display_of(kShown), {1337, 777}, {}, nullptr);
    CHECK(kill(getpid(), SIGUSR1) == 0);
    CHECK(raise(SIGUSR1) == 0);
    CHECK(sys::take_report_request());
    settle(thread);
    thread.stop();
    (void)sys::take_report_request();
    CHECK(!sys::take_report_request());
    CHECK(thread.shown() == 1 && fake.shows().size() == 1);
}
#endif

/** A call runs on the presenter thread, and a device that will not open is told to the caller. */
void calls_and_refusals() {
    test::FakeGpu fake;
    Seen seen;
    sys::PresenterThread thread(gated(fake, seen));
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
    a_held_show_never_stalls_the_guest();
    calls_and_refusals();
    the_desktop_prefers_opengl_with_timer_queries();
    the_startup_line_tells_the_context_and_the_timer();
    black_frames_are_never_shown();
    later_lists_wait_for_the_frame();
    a_round_without_a_frame_runs_no_later_list();
#ifdef SIGUSR1
    the_report_signal_leaves_the_presenter_alone();
#endif
    // The fit is the largest 4 by 3 area, or with Widescreen 16 by 9, centered in the output.
    assert(same(sys::fit_output({800, 600}, false), {0, 0, 800, 600}));
    assert(same(sys::fit_output({1920, 1080}, false), {240, 0, 1440, 1080}));
    assert(same(sys::fit_output({3440, 1440}, false), {760, 0, 1920, 1440}));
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
    assert(same(sys::fit_output({419, 1999}, false), {0, 842, 419, 314}));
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
    assert(p.widescreen && !p.linear && p.brightness == 255);
    options.widescreen = false;
    assert(!renderer::presentation(options).widescreen);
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
    assert((sys::Presentation{} == sys::Presentation{true, false, 255}));

    // Render Scale is the internal resolution of the GS targets. By itself it gives a field of 224
    // rows one target row for each row of the picture in the window, whatever the window.
    options = {};
    constexpr int kFieldRows = 224;
    for (sys::Size out : {sys::Size{1337, 777}, {419, 1999}, {20000, 10984}}) {
        options.widescreen = false;
        const sys::Scale scale = renderer::target_scale(options, out, kFieldRows);
        assert(scale.edge(kFieldRows) == sys::fit_output(out, false).h);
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
