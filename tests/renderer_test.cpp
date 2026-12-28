// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "fakes/fake_disk.h"
#include "fakes/fake_gpu.h"
#include "menu_art_fake.h"
#include "renderer/r_gs_gpu.h"
#include "renderer/r_public.h"
#include "renderer/r_ui.h"
#include "sys/sys_display_modes.h"
#include "ui/ui_public.h"
#include <cassert>
#include <cstring>
#include <utility>
#include <vector>

using namespace dfs::renderer;

static void test_native_menu_keys() {
    // NativeInput edge mapping for Android and Windows menu navigation.
    assert(menu_key_from_native(1u << 4, 128, 128, 128, 128) == OptionsKey::Up);
    assert(menu_key_from_native(1u << 6, 128, 128, 128, 128) == OptionsKey::Down);
    assert(menu_key_from_native(1u << 7, 128, 128, 128, 128) == OptionsKey::Left);
    assert(menu_key_from_native(1u << 5, 128, 128, 128, 128) == OptionsKey::Right);
    assert(menu_key_from_native(1u << 14, 128, 128, 128, 128) == OptionsKey::Confirm);
    assert(menu_key_from_native(1u << 12, 128, 128, 128, 128) == OptionsKey::Back);
    assert(menu_key_from_native(1u << 13, 128, 128, 128, 128) == OptionsKey::Back);
    assert(menu_key_from_native(0, 128, 128, 128, 30) == OptionsKey::Up);
    assert(menu_key_from_native(0, 128, 30, 128, 20) == OptionsKey::None);
}

/** A frame that shows the rectangle of a target at a guest size. */
static Frame frame_of(uint32_t target, dfs::sys::Rect source, dfs::sys::Size size) {
    Frame frame{};
    frame.display.target = target;
    frame.display.source = source;
    frame.size = size;
    return frame;
}

// A frame is a named target with a positive source and a positive guest size. A native target above
// 2048 by 2048, such as 1440p or a 200 percent render scale, is a valid frame.
static void test_frame_has_no_fixed_size_cap() {
    assert(frame_of(1, {0, 0, 2560, 1440}, {2560, 1440}).valid());
    assert(frame_of(1, {0, 0, 16, 4096}, {16, 4096}).valid());
    assert(frame_of(1, {0, 0, 1 << 30, 1 << 30}, {1 << 30, 1 << 30}).valid());
    assert(!frame_of(MOTECH_GPU_NO_NAME, {0, 0, 2560, 1440}, {2560, 1440}).valid());
    assert(!frame_of(1, {0, 0, -2560, -1440}, {2560, 1440}).valid());
    assert(!frame_of(1, {0, 0, 0, 1440}, {2560, 1440}).valid());
    assert(!frame_of(1, {0, 0, 2560, 1440}, {-2560, -1440}).valid());
    assert(!frame_of(1, {0, 0, 2560, 1440}, {0, 1440}).valid());
}

namespace {
dfs::test::FakeGpu *g_pixel_device = nullptr;
/** Serves a queued list at once, as the device thread would. */
void serve_pixels() {
    if (g_pixel_device) {
        (void)dfs::sys::gpu_service(g_pixel_device->api());
    }
}
} // namespace

static int test_main() {
    test_native_menu_keys();
    test_frame_has_no_fixed_size_cap();
    TsOptions options;
    const dfs::sys::Size source{640, 448};
    auto display = display_request(source, options);
    assert(display.size.w == 640 && display.size.h == 448 && !display.vsync);
    // Widescreen is on from the start, and off keeps the 4 by 3 picture unstretched.
    assert(options.widescreen == 1);
    auto plan = layout(source, {800, 600}, options);
    assert(plan.destination.y == 75 && plan.destination.h == 450);
    options.widescreen = 0;
    plan = layout(source, {800, 600}, options);
    assert(plan.destination.w == 800 && plan.destination.h == 600);
    // The game hears the default 16 by 9 shape before it draws its first field.
    static float told = 0.0f;
    Host host{};
    host.view = [](float aspect_scale, int) { told = aspect_scale; };
    configure(host);
    assert(told > 1.33f && told < 1.34f);
    configure({});
    assert(!plan.linear && plan.brightness == 255);
    options.resolution = dfs::sys::resolution_value({1920, 1080});
    options.display_mode = 2;
    options.sync = MOTECH_SYNC_VSYNC;
    display = display_request(source, options);
    assert(display.size.w == 1920 && display.size.h == 1080 && display.mode == 2 && display.vsync);
    options.widescreen = 1;
    options.render_scale = 150;
    options.brightness = 50;
    options.filter = 1;
    plan = layout(source, {800, 600}, options);
    assert(plan.destination.y == 75 && plan.destination.h == 450 && plan.destination.w == 800);
    assert(plan.linear && plan.brightness == 127);
    // The Render Scale sizes the GPU targets: 150 percent of a 640 by 448 frame.
    const auto sized = gs_target_size(10, 448, target_scale(options, {800, 600}, 448));
    assert(sized.w == 960 && sized.h == 672);
    auto wide = layout(source, {2560, 1080}, options).destination;
    assert(wide.x == 0 && wide.y == 0 && wide.w == 2560 && wide.h == 1080);
    auto beyond = layout(source, {16384, 4096}, options).destination;
    assert(beyond.x == (16384 - 14563) / 2 && beyond.w == 14563 && beyond.h == 4096);

    // Out-of-range brightness and zero or negative output sizes stay clamped.
    TsOptions extreme;
    extreme.brightness = 150;
    assert(layout(source, {800, 600}, extreme).brightness == 255);
    extreme.brightness = -20;
    assert(layout(source, {800, 600}, extreme).brightness == 0);
    auto minimized = layout(source, {-10, 0}, extreme);
    assert(minimized.destination.w == 0 && minimized.destination.h == 0);
    assert(overlay(true, true, true) == Overlay::Menu &&
           overlay(true, false, true) == Overlay::Menu);
    assert(overlay(true, true, false) == Overlay::Menu &&
           overlay(true, false, false) == Overlay::Menu);
    assert(overlay(false, true, true) == Overlay::Fps &&
           overlay(false, false, true) == Overlay::None);
    assert(overlay(false, true, false) == Overlay::None &&
           overlay(false, false, false) == Overlay::None);

    {
        // The counter becomes quads of the overlay.
        registry_clear();
        use_fake_art();
        NativeQuadSink sink({320, 240});
        MenuRenderer{sink}.fps_hud({320, 240}, 60, 0.0f);
        const auto ids = sink.submit();
        assert(!ids.empty());
        const auto overlay = overlay_frame(ids, {320, 240});
        assert(!overlay.empty() && !overlay.runs[0].quads.empty());
        registry_clear();
    }

    // The counter measures the swaps the presenter reports, not the frames handed to it. Each case
    // hands a frame over every submit_ns while the screen swaps every swap_ns: fixed rates, then
    // unlimited ones whose submits outrun the screen.
    constexpr uint64_t kStartNs = 1000000000ULL;
    struct Cadence {
        uint64_t submit_ns, swap_ns;
        uint32_t rate;
    };
    for (const Cadence cadence :
         {Cadence{16666667ULL, 16666667ULL, 60}, Cadence{6944444ULL, 6944444ULL, 144},
          Cadence{1111111ULL, 4200000ULL, 238}, Cadence{16666667ULL, 4166667ULL, 240}}) {
        FpsCounter measured;
        uint32_t rate = 0;
        for (uint64_t at = 0; at <= 1600000000ULL; at += cadence.submit_ns)
            rate = measured.sample(kStartNs + at, at / cadence.swap_ns);
        assert(rate + 2 >= cadence.rate && rate <= cadence.rate + 2);
    }

    // The warm up estimate, a single hitch, a pause and a reset.
    FpsCounter counter;
    constexpr uint64_t tick60 = 16666667ULL;
    uint64_t swaps = 100;
    assert(counter.sample(kStartNs, swaps) == 0);
    uint32_t rate = 0;
    for (uint64_t i = 1; i <= 6; ++i)
        rate = counter.sample(kStartNs + i * tick60, ++swaps);
    assert(rate == 60);
    for (uint64_t i = 7; i <= 30; ++i)
        rate = counter.sample(kStartNs + i * tick60, ++swaps);
    assert(rate == 60);
    // A single 2 ms swap must not spike the shown rate.
    uint64_t t = kStartNs + 30 * tick60 + 2000000ULL;
    assert(counter.sample(t, ++swaps) == 60);
    for (int i = 0; i < 16; ++i) {
        t += 33333333ULL;
        rate = counter.sample(t, ++swaps);
    }
    assert(rate >= 29 && rate <= 34);
    // A pause over 1 s restarts the window without reporting 1 FPS.
    t += 3000000000ULL;
    assert(counter.sample(t, ++swaps) == rate);
    counter.reset();
    assert(counter.sample(t + tick60, ++swaps) == 0);

    // A capture reads the display back from the device, so the device here holds the two pixels.
    dfs::test::FakeGpu device;
    device.answer({0xff0000ff, 0xffff0000});
    g_pixel_device = &device;
    dfs::sys::set_gpu_enqueue_hook(serve_pixels);
    const char *path = "renderer-test.png";
    assert(!capture(path, frame_of(MOTECH_GPU_NO_NAME, {0, 0, 2, 1}, {2, 1})));
    assert(!capture(path, frame_of(1, {0, 0, 0, 2}, {2, 1})));
    assert(captured() == 0 && capture(path, frame_of(1, {0, 0, 2, 1}, {2, 1})) && captured() == 1);
    dfs::sys::set_gpu_enqueue_hook(nullptr);
    g_pixel_device = nullptr;
    const std::string saved = dfs::test::fake_disk().text(path);
    const std::vector<unsigned char> bytes(saved.begin(), saved.end());
    assert(bytes.size() > 54 && bytes[0] == 137 && bytes[19] == 2 && bytes[23] == 1);
    // The first stored deflate block starts with filter zero, then red and blue.
    assert(bytes[48] == 0 && bytes[49] == 255 && !bytes[50] && !bytes[51]);
    assert(!bytes[52] && !bytes[53] && bytes[54] == 255);
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
