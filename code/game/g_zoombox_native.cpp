// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_zoombox_native.h"
extern "C" {
#include "g_session.h"
}

namespace {
/** Record offsets, sizes and limits of front/zoombox.c. */
constexpr int kZoomBoxBytes = 40;

/** Returns the zoom box the call names. */
ZoomBox *box(GuestCall &c) {
    return c.memory<ZoomBox>(c.globals.zoomboxes + kZoomBoxBytes * c.arg(0));
}
} // namespace

/** Starts a zoom box on a rectangle. */
void ZoomBoxUnit::zoomboxInit() {
    dfs_zoomboxInit(box(*this), memory<BoxRect>(arg(1)), sarg(2));
}

/** Moves a zoom box to a rectangle. */
void ZoomBoxUnit::zoomboxSet() {
    dfs_zoomboxSet(box(*this), memory<BoxRect>(arg(1)), sarg(2));
}

/** Advances a zoom box by one frame. */
void ZoomBoxUnit::zoomboxTick() {
    dfs_zoomboxTick(box(*this));
}
