// SPDX-License-Identifier: GPL-3.0-or-later
// The menu backdrop on the software device: the two cloud layers cover every shape of output in the
// dark slate palette of the console, the menu picture lies on them unstretched at 4 by 3 with its
// black kept black, and the overlay stays where the placed picture had it.
#include "dfs_check.h"
#include "fakes/soft_gpu.h"
#include "sys/sys_backdrop.h"
#include "sys/sys_software.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <numbers>
#include <string>
#include <vector>

using namespace dfs;

namespace {
constexpr uint32_t kTarget = 7, kOther = 8;
constexpr uint32_t kBlack = 0xFF000000u, kWhite = 0xFFFFFFFFu, kRed = 0xFF0000FFu,
                   kGreen = 0xFF00FF00u;
/** A portrait phone, the console shape, a wide screen and an ultrawide one, all small. */
constexpr sys::Size kShapes[] = {{54, 100}, {72, 54}, {96, 54}, {126, 54}};
/** The most two neighboring pixels of the clouds differ in one channel. */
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

/** A smooth white layer of varying alpha that repeats, so any seam in the drawing shows as a
 *  jump. The level is its mean alpha in the console units. */
sys::CloudTexture waves_of(int side, int level) {
    sys::CloudTexture out{side, side, {}};
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            const auto turn = [&](int v) {
                return std::sin(2.0f * std::numbers::pi_v<float> * static_cast<float>(v) /
                                static_cast<float>(side));
            };
            const auto alpha =
                static_cast<uint32_t>(level + static_cast<int>(30.0f * turn(x) * turn(y)));
            out.texels.push_back(0x00FFFFFFu | (alpha << 24u));
        }
    }
    return out;
}

const sys::CloudPair &smooth_pair() {
    static const sys::CloudPair pair{waves_of(16, 90), waves_of(16, 100)};
    return pair;
}

sys::Presentation smoky(sys::Backdrop backdrop, bool widescreen) {
    sys::Presentation placement;
    placement.widescreen = widescreen;
    placement.backdrop = backdrop;
    placement.clouds = &smooth_pair();
    placement.clouds_at = sys::phase_at(1234, sys::kNtscFieldLines);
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

/** Every pixel of every shape is cloud, and no two neighbors jump. */
void the_clouds_fill_every_shape() {
    for (const sys::Size size : kShapes) {
        test::SoftGpu soft;
        const auto shown = soft.show({}, size, smoky(sys::Backdrop::Alone, true));
        int black = 0, jumps = 0;
        for (int y = 0; y < size.h; ++y) {
            for (int x = 0; x < size.w; ++x) {
                const size_t at =
                    static_cast<size_t>(y) * static_cast<size_t>(size.w) + static_cast<size_t>(x);
                black += shown[at] == kBlack ? 1 : 0;
                jumps += x > 0 && apart(shown[at], shown[at - 1]) > kJump ? 1 : 0;
                jumps += y > 0 && apart(shown[at], shown[at - static_cast<size_t>(size.w)]) > kJump
                             ? 1
                             : 0;
            }
        }
        CHECK(black == 0 && jumps == 0);
    }
}

/** The smoke of a host without a disc is dark slate: blue leads, and no teal or bright purple. */
void the_smoke_is_dark_slate() {
    test::SoftGpu soft;
    auto placement = smoky(sys::Backdrop::Alone, true);
    placement.clouds = nullptr;
    const auto shown = soft.show({}, {96, 54}, placement);
    int teal = 0, bright = 0, purple = 0, darkest = 255, lightest = 0;
    for (const uint32_t pixel : shown) {
        const int r = channel(pixel, 0), g = channel(pixel, 8), b = channel(pixel, 16);
        teal += g > r + 2 ? 1 : 0;
        purple += r > g + 2 ? 1 : 0;
        bright += std::max({r, g, b}) > 100 ? 1 : 0;
        darkest = std::min(darkest, b);
        lightest = std::max(lightest, b);
    }
    CHECK(teal == 0 && purple == 0 && bright == 0);
    CHECK(darkest < 20 && lightest > 50);
    const auto &smoke = sys::smoke_layers();
    CHECK(smoke[0].width == 256 && smoke[0].texels != smoke[1].texels);
    // The last column runs on into the first as smoothly as two neighbors inside.
    int across = 0, inside = 0;
    for (int y = 0; y < smoke[0].height; ++y) {
        const size_t row = static_cast<size_t>(y) * 256;
        across +=
            std::abs(channel(smoke[0].texels[row], 24) - channel(smoke[0].texels[row + 255], 24));
        inside += std::abs(channel(smoke[0].texels[row + 127], 24) -
                           channel(smoke[0].texels[row + 128], 24));
    }
    CHECK(across < inside * 2 + 256);
}

/** A step across the edges of a layer is taken out, and its middle keeps its values. */
void an_edge_step_is_taken_out() {
    constexpr int kSide = 64;
    std::vector<uint8_t> plane(size_t{kSide} * kSide);
    for (int y = 0; y < kSide; ++y) {
        for (int x = 0; x < kSide; ++x) {
            plane[static_cast<size_t>(y * kSide + x)] = static_cast<uint8_t>(40 + x + y);
        }
    }
    sys::tile_alpha(plane, kSide, kSide);
    for (int i = 0; i < kSide; ++i) {
        CHECK(std::abs(plane[static_cast<size_t>(i * kSide)] -
                       plane[static_cast<size_t>(i * kSide + kSide - 1)]) <= 1);
        CHECK(std::abs(plane[static_cast<size_t>(i)] -
                       plane[static_cast<size_t>((kSide - 1) * kSide + i)]) <= 1);
    }
    CHECK(plane[static_cast<size_t>(32 * kSide + 32)] == 104);
}

/** The layers move with their phase, at the speeds of the console, and repeat. */
void the_clouds_move() {
    const sys::Rect area{0, 0, 72, 54};
    const auto &layer = smooth_pair()[0];
    const auto at = [&](uint64_t ms) {
        return sys::wave_mesh(0, {72, 54}, area, sys::phase_at(ms, sys::kNtscFieldLines), layer);
    };
    const auto first = at(0), later = at(4000);
    CHECK(first.size() == later.size() && !first.empty());
    bool moved = false;
    for (size_t i = 0; i < first.size(); ++i) {
        moved = moved || (first[i].x != later[i].x && first[i].t != later[i].t);
    }
    CHECK(moved);
    const auto second = sys::phase_at(1000, sys::kPalFieldLines);
    CHECK(std::fabs(second.scroll_y1 - 0.048f) < 1e-6f);
    CHECK(std::fabs(second.scroll_y2 - 0.021f) < 1e-6f);
    CHECK(second.scroll_x1 == 0.2f && second.scroll_x2 == 0.0f);
    CHECK(second.field_height == sys::kPalFieldLines);
    CHECK(sys::phase_at(62832, sys::kNtscFieldLines).time < 0.001f);
    CHECK(sys::wave_mesh(0, {0, 4}, area, second, layer).empty());
}

/** Black in the picture stays black, white stays white, the rest is cloud, and the picture is 4
 *  by 3. */
void the_menu_lies_on_the_clouds() {
    for (const sys::Size size : kShapes) {
        test::SoftGpu soft;
        g_api = &soft.api();
        sys::set_gpu_enqueue_hook(serve);
        queue_target(kTarget, {64, 48}, kBlack, kWhite);
        sys::set_gpu_enqueue_hook(nullptr);
        sys::GpuDisplay display;
        display.target = kTarget;
        display.source = {0, 0, 64, 48};
        const auto alone = soft.show({}, size, smoky(sys::Backdrop::Alone, false));
        const auto shown = soft.show(display, size, smoky(sys::Backdrop::Behind, false));
        const sys::Rect dest = sys::fit_output(size, false);
        const auto at = [&](const std::vector<uint32_t> &pixels, int x, int y) {
            return pixels[static_cast<size_t>(y) * static_cast<size_t>(size.w) +
                          static_cast<size_t>(x)];
        };
        const int middle = dest.y + dest.h / 2;
        CHECK(at(shown, dest.x + dest.w / 4, middle) == kBlack);
        CHECK(at(shown, dest.x + dest.w * 3 / 4, middle) == kWhite);
        // Past the picture the clouds are as without it.
        if (dest.x > 0 || dest.y > 0) {
            CHECK(at(shown, 0, 0) == at(alone, 0, 0));
            CHECK(at(shown, size.w - 1, size.h - 1) == at(alone, size.w - 1, size.h - 1));
        }
    }
}

/** Another pair of layers takes the place of the first on the device. */
void new_layers_replace_the_old() {
    test::SoftGpu soft;
    const sys::Size size{72, 54};
    const auto placement = smoky(sys::Backdrop::Alone, false);
    const auto first = soft.show({}, size, placement);
    static const sys::CloudPair dim{waves_of(8, 35), waves_of(8, 40)};
    auto other = placement;
    other.clouds = &dim;
    CHECK(soft.show({}, size, other) != first);
    CHECK(soft.show({}, size, placement) == first);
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
    const auto shown = soft.show(display, size, smoky(sys::Backdrop::Behind, false));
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

/** At a turn of a landscape window a menu backdrop reaches every pixel on the glass, with the menu
 *  picture behind it or without. */
void a_turned_backdrop_covers_the_window(uint32_t turns) {
    constexpr sys::Size kGlass{192, 108};
    int black = 0, pictures = 0;
    sys::SoftwareDevice device([&](std::span<const uint32_t> pixels, sys::Size size) {
        CHECK(size.w == kGlass.w && size.h == kGlass.h);
        black += static_cast<int>(std::count(pixels.begin(), pixels.end(), kBlack));
        ++pictures;
    });
    g_api = &device.api();
    sys::set_gpu_enqueue_hook(serve);
    queue_target(kTarget, {64, 48}, kWhite, kWhite);
    sys::set_gpu_enqueue_hook(nullptr);
    sys::GpuDisplay display;
    display.target = kTarget;
    display.source = {0, 0, 64, 48};
    for (const auto backdrop :
         {sys::Backdrop::Alone, sys::Backdrop::Behind, sys::Backdrop::Around}) {
        auto placement = smoky(backdrop, true);
        placement.turns = turns;
        device.show(display, sys::turned_size(kGlass, turns), placement, nullptr);
    }
    CHECK(pictures == 3 && black == 0);
}

/** A picture in a column keeps its whole width, where it stands without smoke, and the smoke lies
 *  above and below it. */
void the_smoke_goes_around_the_whole_picture() {
    constexpr sys::Size kColumn{108, 192};
    test::SoftGpu soft;
    g_api = &soft.api();
    sys::set_gpu_enqueue_hook(serve);
    sys::GpuList list;
    list.create_target(kTarget, {64, 48}, false);
    const std::array pixels{kRed, kBlack, kBlack, kBlack, kBlack, kBlack, kBlack, kGreen};
    list.upload_target(kTarget, {0, 0, 64, 48}, {8, 1}, pixels);
    sys::gpu_enqueue(std::move(list));
    sys::set_gpu_enqueue_hook(nullptr);
    sys::GpuDisplay display;
    display.target = kTarget;
    display.source = {0, 0, 64, 48};
    const auto alone = soft.show({}, kColumn, smoky(sys::Backdrop::Alone, true));
    const auto shown = soft.show(display, kColumn, smoky(sys::Backdrop::Around, true));
    const sys::Rect dest = sys::fit_output(kColumn, true);
    const int middle = dest.y + dest.h / 2;
    const auto at = [&](int x) { return shown[static_cast<size_t>(middle * kColumn.w + x)]; };
    CHECK(channel(at(dest.x + dest.w / 16), 0) > 200);
    CHECK(channel(at(dest.x + dest.w * 15 / 16), 8) > 200);
    CHECK(shown.front() == alone.front() && shown.back() == alone.back());
}

/** A device owner that brings no cache is refused. */
void a_backdrop_needs_its_cache() {
    test::SoftGpu soft;
    bool refused = false;
    try {
        sys::gpu_show(soft.api(), {}, {8, 8}, smoky(sys::Backdrop::Alone, true), nullptr);
    } catch (const std::logic_error &) {
        refused = true;
    }
    CHECK(refused);
}
} // namespace

int main(int argc, char **argv) {
    test_begin();
    CaseGroup cases(argc, argv);
    cases.run("the_clouds_fill_every_shape", the_clouds_fill_every_shape);
    cases.run("the_smoke_is_dark_slate", the_smoke_is_dark_slate);
    cases.run("an_edge_step_is_taken_out", an_edge_step_is_taken_out);
    cases.run("the_clouds_move", the_clouds_move);
    cases.run("the_menu_lies_on_the_clouds", the_menu_lies_on_the_clouds);
    cases.run("new_layers_replace_the_old", new_layers_replace_the_old);
    cases.run("a_wide_picture_keeps_its_middle", a_wide_picture_keeps_its_middle);
    cases.run("fields_weave", fields_weave);
    cases.run("the_overlay_stays_in_place", the_overlay_stays_in_place);
    // Each turn is a case of its own. All four together do not fit the budget of a unit test.
    for (uint32_t turns = 0; turns < 4; ++turns) {
        const std::string name = "a_turned_backdrop_covers_the_window_" + std::to_string(turns);
        cases.run_heavy(name.c_str(), [turns] { a_turned_backdrop_covers_the_window(turns); });
    }
    cases.run("the_smoke_goes_around_the_whole_picture", the_smoke_goes_around_the_whole_picture);
    cases.run("a_backdrop_needs_its_cache", a_backdrop_needs_its_cache);
    return test_finish();
}
