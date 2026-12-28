// SPDX-License-Identifier: GPL-3.0-or-later
// The menu backdrop on the software device: the mist covers every shape of output without a black
// pixel or a jump, the menu picture lies on it unstretched at 4 by 3, black lets the mist through,
// and the overlay stays where the placed picture had it.
#include "dfs_check.h"
#include "fakes/soft_gpu.h"
#include "sys/sys_backdrop.h"
#include <algorithm>
#include <cstdlib>
#include <vector>

using namespace dfs;

namespace {
constexpr uint32_t kTarget = 7, kOther = 8;
constexpr uint32_t kBlack = 0xFF000000u, kWhite = 0xFFFFFFFFu, kRed = 0xFF0000FFu,
                   kGreen = 0xFF00FF00u;
/** A portrait phone, the console shape, a wide screen and an ultrawide one, all small. */
constexpr sys::Size kShapes[] = {{54, 100}, {72, 54}, {96, 54}, {126, 54}};
/** The most two neighboring mist pixels differ in one channel. */
constexpr int kJump = 40;

const MoTechGpuApi *g_api = nullptr;

void serve() {
    (void)sys::gpu_service(*g_api);
}

/** Queues a target whose left half has one color and whose right half another. */
void queue_target(uint32_t name, sys::Size size, uint32_t left, uint32_t right) {
    sys::GpuList list;
    list.create_target(name, size, false);
    const std::array pixels{left, right};
    list.upload_target(name, {0, 0, size.w, size.h}, {2, 1}, pixels);
    sys::gpu_enqueue(std::move(list));
}

sys::Presentation misted(sys::Backdrop backdrop, bool widescreen) {
    sys::Presentation placement;
    placement.widescreen = widescreen;
    placement.backdrop = backdrop;
    placement.backdrop_ms = 1234;
    return placement;
}

int channel(uint32_t pixel, int shift) {
    return static_cast<int>((pixel >> static_cast<unsigned>(shift)) & 0xFFu);
}

int apart(uint32_t a, uint32_t b) {
    return std::max({std::abs(channel(a, 0) - channel(b, 0)),
                     std::abs(channel(a, 8) - channel(b, 8)),
                     std::abs(channel(a, 16) - channel(b, 16))});
}

/** Every pixel of every shape is mist, and no two neighbors jump. */
void the_mist_fills_every_shape() {
    for (const sys::Size size : kShapes) {
        test::SoftGpu soft;
        const auto shown = soft.show({}, size, misted(sys::Backdrop::Alone, true));
        int black = 0, jumps = 0;
        for (int y = 0; y < size.h; ++y) {
            for (int x = 0; x < size.w; ++x) {
                const size_t at = static_cast<size_t>(y) * static_cast<size_t>(size.w) +
                                  static_cast<size_t>(x);
                black += shown[at] == kBlack ? 1 : 0;
                jumps += x > 0 && apart(shown[at], shown[at - 1]) > kJump ? 1 : 0;
                jumps += y > 0 && apart(shown[at], shown[at - static_cast<size_t>(size.w)]) > kJump
                             ? 1
                             : 0;
            }
        }
        if (black != 0 || jumps != 0) {
            std::fprintf(stderr, "%dx%d black %d jumps %d first %08x %08x %08x\n", size.w, size.h,
                         black, jumps, shown[0], shown[1], shown[shown.size() / 2]);
        }
        CHECK(black == 0 && jumps == 0);
    }
}

/** The mist moves with time and repeats after its loop. */
void the_mist_moves() {
    const auto first = sys::mist_mesh({64, 64}, 0);
    const auto later = sys::mist_mesh({64, 64}, 4000);
    const auto looped = sys::mist_mesh({64, 64}, sys::kMistLoopMs);
    CHECK(first.size() == later.size() && first.size() == looped.size() && !first.empty());
    bool moved = false, same = true;
    for (size_t i = 0; i < first.size(); ++i) {
        moved = moved || first[i].r != later[i].r;
        same = same && first[i].r == looped[i].r && first[i].b == looped[i].b;
    }
    CHECK(moved && same);
    CHECK(sys::mist_mesh({0, 4}, 0).empty());
}

/** Black in the picture keeps the mist, white stays white, and the picture is 4 by 3. */
void the_menu_lies_on_the_mist() {
    for (const sys::Size size : kShapes) {
        test::SoftGpu soft;
        g_api = &soft.api();
        sys::set_gpu_enqueue_hook(serve);
        queue_target(kTarget, {64, 48}, kBlack, kWhite);
        sys::set_gpu_enqueue_hook(nullptr);
        sys::GpuDisplay display;
        display.target = kTarget;
        display.source = {0, 0, 64, 48};
        const auto alone = soft.show({}, size, misted(sys::Backdrop::Alone, false));
        const auto shown = soft.show(display, size, misted(sys::Backdrop::Behind, false));
        const sys::Rect dest = sys::fit_output(size, false);
        const auto at = [&](const std::vector<uint32_t> &pixels, int x, int y) {
            return pixels[static_cast<size_t>(y) * static_cast<size_t>(size.w) +
                          static_cast<size_t>(x)];
        };
        const int middle = dest.y + dest.h / 2;
        CHECK(at(shown, dest.x + dest.w / 4, middle) == at(alone, dest.x + dest.w / 4, middle));
        CHECK(at(shown, dest.x + dest.w * 3 / 4, middle) == kWhite);
        CHECK(at(shown, 0, 0) == at(alone, 0, 0));
        CHECK(at(shown, size.w - 1, size.h - 1) == at(alone, size.w - 1, size.h - 1));
    }
}

/** A widescreen picture shows only the middle where the game drew its menu. */
void a_wide_picture_keeps_its_middle() {
    const sys::Rect source{0, 0, 640, 448};
    const sys::Rect part = sys::menu_part(source, {1600, 900});
    CHECK(part.x == 80 && part.w == 480 && part.h == 448);
    CHECK(sys::menu_part(source, {640, 480}).w == 640);
    CHECK(sys::menu_part(source, {0, 0}).w == 640);
}

/** A woven picture takes each row from the field of its parity. */
void fields_weave() {
    test::SoftGpu soft;
    g_api = &soft.api();
    sys::set_gpu_enqueue_hook(serve);
    queue_target(kTarget, {40, 30}, kRed, kRed);
    queue_target(kOther, {40, 30}, kGreen, kGreen);
    sys::set_gpu_enqueue_hook(nullptr);
    sys::GpuDisplay display;
    display.target = kTarget;
    display.other_field = kOther;
    display.source = {0, 0, 40, 30};
    const sys::Size size{40, 30};
    const auto shown = soft.show(display, size, misted(sys::Backdrop::Behind, false));
    const auto column = [&](int y) { return shown[static_cast<size_t>(y * size.w + size.w / 2)]; };
    CHECK(channel(column(14), 0) > channel(column(14), 8));
    CHECK(channel(column(15), 8) > channel(column(15), 0));
}

/** The overlay keeps its place in the picture when the show covers the whole output. */
void the_overlay_stays_in_place() {
    sys::OverlayFrame frame;
    frame.design = {100, 50};
    frame.runs.resize(1);
    frame.runs[0].quads = {{10, 5, 20, 10, 0, 0, 1, 1, {1, 1, 1, 1}}};
    frame.runs[0].vertices = {{100, 50, 0, 0, {1, 1, 1, 1}}};
    const auto moved = sys::on_output(frame, {0, 75, 200, 100}, {200, 250});
    CHECK(moved.design.w == 200 && moved.design.h == 250);
    const auto &quad = moved.runs[0].quads[0];
    CHECK(quad.x == 20 && quad.y == 85 && quad.width == 40 && quad.height == 20);
    CHECK(moved.runs[0].vertices[0].x == 200 && moved.runs[0].vertices[0].y == 175);
}

/** A device owner that brings no cache is refused. */
void a_backdrop_needs_its_cache() {
    test::SoftGpu soft;
    bool refused = false;
    try {
        sys::gpu_show(soft.api(), {}, {8, 8}, misted(sys::Backdrop::Alone, true), nullptr);
    } catch (const std::logic_error &) {
        refused = true;
    }
    CHECK(refused);
}
} // namespace

int main() {
    test_begin();
    the_mist_fills_every_shape();
    the_mist_moves();
    the_menu_lies_on_the_mist();
    a_wide_picture_keeps_its_middle();
    fields_weave();
    the_overlay_stays_in_place();
    a_backdrop_needs_its_cache();
    return test_finish();
}
