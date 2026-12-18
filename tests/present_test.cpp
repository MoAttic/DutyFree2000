// SPDX-License-Identifier: GPL-3.0-or-later
// The hardware present seam: placement, filter and brightness are GPU parameters, an overlay is the only case that
// still composes pixels on the CPU, and desktop and Android fit the output the same way.
#include "renderer/r_public.h"
#include "ui/ui_options.h"
#include <cassert>
#include <cstdio>

using namespace dfs;

static bool same(sys::Rect a, sys::Rect b) { return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; }

int main() {
    // The fit is the whole output, or the largest 16 by 9 area centered in it.
    assert(same(sys::fit_output({800, 600}, false), {0, 0, 800, 600}));
    assert(same(sys::fit_output({800, 600}, true), {0, 75, 800, 450}));
    assert(same(sys::fit_output({2560, 1080}, true), {320, 0, 1920, 1080}));
    assert(same(sys::fit_output({1920, 1080}, true), {0, 0, 1920, 1080}));
    assert(same(sys::fit_output({-10, 0}, true), {0, 0, 0, 0}));
    // No upper size: a very large output still fits without a fixed table.
    assert(same(sys::fit_output({16384, 4096}, true), {(16384 - 7281) / 2, 0, 7281, 4096}));

    // The desktop layout and the Android presentation place a frame the same way.
    TsOptions options;
    for (bool wide : {false, true}) {
        options.widescreen = wide;
        for (sys::Size out : {sys::Size{640, 480}, {1280, 720}, {3440, 1440}, {1080, 2400}})
            assert(same(renderer::layout({640, 448}, out, options).destination, sys::fit_output(out, wide)));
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
    assert(renderer::presentation(options).brightness == renderer::layout({640, 448}, {800, 600}, options).brightness);
    assert((sys::Presentation{} == sys::Presentation{false, false, 255}));

    // Only a menu or the frame counter in gameplay needs pixels composed on the CPU.
    using renderer::Overlay;
    assert(renderer::overlay(false, false, true) == Overlay::None);
    assert(renderer::overlay(false, true, false) == Overlay::None);
    assert(renderer::overlay(false, true, true) == Overlay::Fps);
    assert(renderer::overlay(true, false, false) == Overlay::Menu);
    std::printf("present ok\n");
    return 0;
}
