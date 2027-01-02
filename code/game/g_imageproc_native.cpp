// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_imageproc_native.h"
#include "g_rooms.h"

namespace {
/** Record offsets, sizes and limits of fx/imageproc.c. */
constexpr int kLocalPlayerLast = 3;
constexpr int kLocalPlayerMax = 4;
} // namespace

/** Tells whether the fisheye effect is on for the current player. */
void ImageProcUnit::ipIsFisheyeOn() {
    result(word(globals.ipfisheye + kWordBytes * word(word(globals.currentplayer))));
}

/** Clears the image processing effects of every local player. */
void ImageProcUnit::ipTick() {
    auto &s = globals;
    for (unsigned i = 0; i < kLocalPlayerMax; ++i) {
        for (auto p : {s.ipdefocus, s.ipinvert, s.ipblur, s.ipfisheye, s.ipviewzb}) {
            slot(p + kWordBytes * i) = 0;
        }
        if (i < kLocalPlayerLast && runtime->eeCheckpointDue()) {
            return;
        }
    }
}

/** Ends the world of a view: lvGfx draws the screen effects, the HUD and the menus from here on. */
void ImageProcUnit::ipGfx() {
    rooms_end_world(*this);
    runBody();
}
