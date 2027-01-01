// SPDX-License-Identifier: GPL-3.0-or-later
// When a turned or resized window has its last frame shown again.
#include "dfs_check.h"
#include "sys/sys_redraw.h"

namespace {
using dfs::sys::ResizeRedraw;

void nothing_is_shown_again_before_the_first_frame() {
    ResizeRedraw redraw;
    redraw.resized();
    CHECK(!redraw.due(0));
}

void a_new_size_shows_the_last_frame_twice() {
    ResizeRedraw redraw;
    redraw.shown(3);
    CHECK(!redraw.due(3));
    redraw.resized();
    for (int turn = 0; turn < dfs::sys::kResizeShows; ++turn) {
        CHECK(redraw.due(3));
        redraw.shown(3);
    }
    CHECK(!redraw.due(3));
}

void a_phone_turned_again_and_again_is_redrawn_each_time() {
    ResizeRedraw redraw;
    redraw.shown(1);
    for (int turn = 0; turn < 4; ++turn) {
        redraw.resized();
        CHECK(redraw.due(1));
        redraw.shown(1);
        redraw.shown(1);
        CHECK(!redraw.due(1));
    }
}

void a_target_drawn_on_since_is_left_to_the_next_frame() {
    ResizeRedraw redraw;
    redraw.shown(3);
    redraw.resized();
    CHECK(!redraw.due(4));
    redraw.shown(5);
    CHECK(redraw.due(5));
    redraw.shown(6);
    CHECK(!redraw.due(6));
}
} // namespace

int main() {
    test_begin();
    nothing_is_shown_again_before_the_first_frame();
    a_new_size_shows_the_last_frame_twice();
    a_phone_turned_again_and_again_is_redrawn_each_time();
    a_target_drawn_on_since_is_left_to_the_next_frame();
    return test_finish();
}
