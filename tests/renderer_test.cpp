// SPDX-License-Identifier: GPL-3.0-or-later
#include "renderer/r_public.h"
#include "sys/sys_soft_canvas.h"
#include "ui/ui_public.h"
#include <cassert>
#include <fstream>
#include <vector>

using namespace dfs::renderer;

static void test_soft_canvas_and_native_menu_keys() {
    std::vector<uint32_t> fb(16 * 16, 0xff204060u);
    dfs::sys::SoftCanvas canvas;
    canvas.bind(fb.data(), {16, 16});
    const dfs::sys::Rect clip{2, 2, 6, 6};
    canvas.clip(&clip);
    canvas.fill({0, 0, 16, 16}, 0xff0000ffu); // opaque red in RRGGBBAA -> 0xff0000ff in AABBGGRR
    assert(fb[0] == 0xff204060u);
    assert(fb[2 * 16 + 2] == 0xff0000ffu);
    assert(fb[8 * 16 + 8] == 0xff204060u);
    canvas.clip(nullptr);

    // Alpha blend 50% green onto opaque red.
    canvas.fill({2, 2, 1, 1}, 0x00ff0080u);
    const uint32_t blended = fb[2 * 16 + 2];
    assert((blended & 255u) < 140 && ((blended >> 8) & 255u) > 120);

    // Atlas upload and icon draw.
    const uint32_t icon_pixels[4] = {0xff00ff00u, 0xff00ff00u, 0xff00ff00u, 0xff00ff00u};
    assert(!canvas.atlas_ready() && canvas.upload_atlas(icon_pixels, {2, 2}) && canvas.atlas_ready());
    canvas.draw_icon({0, 0, 2, 2}, {10, 10, 4, 4});
    assert(fb[10 * 16 + 10] == 0xff00ff00u && fb[13 * 16 + 13] == 0xff00ff00u);

    // Brightness scaling.
    uint32_t px = 0xff6432c8u;
    dfs::sys::SoftCanvas::apply_brightness(&px, 1, 50);
    assert((px & 255u) == 100 && ((px >> 8) & 255u) == 25 && ((px >> 16) & 255u) == 50);

    // NativeInput edge mapping for Android and Windows menu navigation.
    assert(menu_key_from_native(1u << 4, 128, 128, 128, 128) == OptionsKey::Up);
    assert(menu_key_from_native(1u << 6, 128, 128, 128, 128) == OptionsKey::Down);
    assert(menu_key_from_native(1u << 7, 128, 128, 128, 128) == OptionsKey::Left);
    assert(menu_key_from_native(1u << 5, 128, 128, 128, 128) == OptionsKey::Right);
    assert(menu_key_from_native(1u << 14, 128, 128, 128, 128) == OptionsKey::Confirm);
    assert(menu_key_from_native(1u << 13, 128, 128, 128, 128) == OptionsKey::Back);
    assert(menu_key_from_native(0, 128, 128, 128, 30) == OptionsKey::Up);
    assert(menu_key_from_native(0, 128, 30, 128, 20) == OptionsKey::None);
}

int main() {
    test_soft_canvas_and_native_menu_keys();
    TsOptions options;
    const dfs::sys::Size source{640, 448};
    auto display = display_request(source, options);
    assert(display.size.w == 640 && display.size.h == 448 && !display.vsync);
    auto plan = layout(source, {800, 600}, options);
    assert(plan.destination.w == 800 && plan.destination.h == 600);
    assert(!plan.target.w && !plan.target.h && !plan.linear && plan.brightness == 255);
    options.resolution = 3;
    options.display_mode = 2;
    options.vsync = 1;
    display = display_request(source, options);
    assert(display.size.w == 1920 && display.size.h == 1080 && display.mode == 2 && display.vsync);
    options.widescreen = 1;
    options.render_scale = 150;
    options.brightness = 50;
    options.filter = 1;
    plan = layout(source, {800, 600}, options);
    assert(plan.destination.y == 75 && plan.destination.h == 450 && plan.destination.w == 800);
    assert(plan.target.w == 960 && plan.target.h == 672 && plan.linear && plan.brightness == 127);
    auto wide = layout(source, {2560, 1080}, options).destination;
    assert(wide.x == 320 && wide.y == 0 && wide.w == 1920 && wide.h == 1080);
    assert(overlay(true, true) == Overlay::Menu && overlay(true, false) == Overlay::Menu);
    assert(overlay(false, true) == Overlay::Fps && overlay(false, false) == Overlay::None);

    // Smoothed FPS counter averages across a 500 ms window and ignores single-frame spikes and pauses.
    FpsCounter counter;
    constexpr uint64_t tick60 = 16666667ULL;
    assert(counter.sample(1000000000ULL) == 0);
    uint32_t rate = 0;
    for (uint64_t i = 1; i <= 30; ++i) rate = counter.sample(1000000000ULL + i * tick60);
    assert(rate == 60);
    // A single 2 ms burst followed by 33 ms frames must not spike to 450 FPS.
    uint64_t t = 1000000000ULL + 30 * tick60;
    t += 2000000ULL;
    assert(counter.sample(t) == 60);
    for (int i = 0; i < 16; ++i) {
        t += 33333333ULL;
        rate = counter.sample(t);
    }
    assert(rate >= 29 && rate <= 34);
    // Pause gap over 1 s resets the window without reporting 1 FPS.
    t += 3000000000ULL;
    assert(counter.sample(t) == rate);
    counter.reset();
    assert(counter.sample(t + tick60) == 0);

    const uint32_t pixels[] = {0xff0000ff, 0xffff0000};
    const char *path = "renderer-test.png";
    assert(!capture(path, {pixels, {1, 1}}));
    assert(!capture(path, {pixels, {0, 2}}));
    assert(captured() == 0 && capture(path, {pixels, {2, 1}}) && captured() == 1);
    std::ifstream file(path, std::ios::binary);
    std::vector<unsigned char> bytes(std::istreambuf_iterator<char>{file}, {});
    assert(bytes.size() > 54 && bytes[0] == 137 && bytes[19] == 2 && bytes[23] == 1);
    // The first stored deflate block starts with filter zero, then red and blue.
    assert(bytes[48] == 0 && bytes[49] == 255 && !bytes[50] && !bytes[51]);
    assert(!bytes[52] && !bytes[53] && bytes[54] == 255);
    std::filesystem::remove(path);
}
