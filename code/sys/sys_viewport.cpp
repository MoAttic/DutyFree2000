// SPDX-License-Identifier: GPL-3.0-or-later
// Where the picture of the game lands in an output of any size, by the MoTech viewport math.
#include "sys_public.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <stdexcept>

namespace dfs::sys {
namespace {
/** The narrowest and widest picture of Widescreen. Without it the picture is 4 by 3. */
constexpr float kWideAspect = 16.0f / 9.0f, kUltrawideAspect = 32.0f / 9.0f;
/** The rounding of a float edge that still counts as the whole pixel above it. */
constexpr float kEdgeSlack = 0.01f;
/** The turn of the picture, which the drawing and the event threads read. */
std::atomic<uint32_t> g_turns{0};

/** The whole pixels in a fitted length. */
int whole(float length) {
    return static_cast<int>(std::floor(length + kEdgeSlack));
}
} // namespace

Size turned_size(Size size, uint32_t turns) {
    return turns % 2 == 0 ? size : Size{size.h, size.w};
}

void set_screen_turns(uint32_t turns) {
    g_turns.store(turns, std::memory_order_release);
}

uint32_t screen_turns() {
    return g_turns.load(std::memory_order_acquire);
}

Rect fit_output(Size output, bool widescreen) {
    const Rect all{0, 0, std::max(output.w, 0), std::max(output.h, 0)};
    const auto w = static_cast<float>(all.w);
    const auto h = static_cast<float>(all.h);
    float aspect = 0.0f;
    // An output without an area has no aspect, and nothing is shown in it.
    if (motech_viewport_aspect(w, h, &aspect) != MOTECH_OK) {
        return all;
    }
    // The picture is never stretched: it keeps a shape the game draws, centered in the output.
    const float shape =
        widescreen ? std::clamp(aspect, kWideAspect, kUltrawideAspect) : kBaseAspect;
    MoTechViewportRect fit{};
    if (motech_viewport_fit(w, h, shape, &fit) != MOTECH_OK) {
        return all;
    }
    const Rect dest{0, 0, std::min(whole(fit.w), all.w), std::min(whole(fit.h), all.h)};
    return {(all.w - dest.w) / 2, (all.h - dest.h) / 2, dest.w, dest.h};
}

Rect split_view(Size screen, uint32_t views, uint32_t view) {
    MoTechViewportGridSpec spec{};
    spec.area = {0, 0, screen.w, screen.h};
    spec.count = views;
    const bool shaped =
        motech_viewport_aspect(static_cast<float>(screen.w), static_cast<float>(screen.h),
                               &spec.cell_aspect) == MOTECH_OK;
    MoTechViewportGridLayout grid{};
    if (!shaped || motech_viewport_grid_plan(&spec, &grid) != MOTECH_OK) {
        throw std::invalid_argument("The screen cannot be split into so many views");
    }
    // The empty places of the last row count as views of the same grid.
    spec.columns = grid.columns;
    spec.count = grid.columns * grid.rows;
    if (motech_viewport_grid_plan(&spec, &grid) != MOTECH_OK) {
        throw std::logic_error("A full grid does not fit where its rows did");
    }
    MoTechViewportCell cell{};
    if (motech_viewport_grid_cell(&grid, view, &cell) != MOTECH_OK) {
        throw std::invalid_argument("The split screen has no such view");
    }
    return {cell.scissor.px_x, cell.scissor.px_y, cell.scissor.px_w, cell.scissor.px_h};
}

float view_aspect_scale(Size output, bool widescreen) {
    const Rect dest = fit_output(output, widescreen);
    float aspect = 0.0f;
    if (!widescreen || motech_viewport_aspect(static_cast<float>(dest.w),
                                              static_cast<float>(dest.h), &aspect) != MOTECH_OK) {
        return 1.0f;
    }
    return std::max(aspect / kBaseAspect, 1.0f);
}
} // namespace dfs::sys
