// SPDX-License-Identifier: GPL-3.0-or-later
#include "renderer/r_public.h"
#include "ui/ui_public.h"
#include <cassert>
#include <fstream>
#include <vector>

using namespace dfs::renderer;

int main() {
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
    assert(due(101, 100, options));
    options.cap_policy = 1;
    assert(due(1, 0, options) && !due(101, 100, options));
    assert(due(100 + 1000000000 / options.cap_hz, 100, options));
    assert(overlay(true, true) == Overlay::Menu && overlay(true, false) == Overlay::Menu);
    assert(overlay(false, true) == Overlay::Fps && overlay(false, false) == Overlay::None);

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
