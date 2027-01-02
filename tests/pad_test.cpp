// SPDX-License-Identifier: GPL-3.0-or-later
// The scripted presses and the host input that make the pad of player one.
#include "client/in_public.h"
#include "dfs_check.h"
#include <initializer_list>

namespace {
/** The bits of the buttons that the scripts here name. */
constexpr uint16_t kStart = 0x8, kUp = 0x10, kL1 = 0x400, kCross = 0x4000;

/** Each press holds its buttons for its own fields. */
void a_script_presses_at_its_fields() {
    CHECK(pad_script("10:5:start,12:20:cross+up,100:1:l1") == 3);
    CHECK(pad_held(9) == 0 && pad_held(10) == kStart);
    CHECK(pad_held(14) == (kStart | kCross | kUp) && pad_held(15) == (kCross | kUp));
    CHECK(pad_held(32) == 0 && pad_held(100) == kL1);
    CHECK(pad_script("bad,1:2:nobutton,3:4") == 0);
}

/** A run without a window plays the list that is built in, and one with a window plays none. */
void a_window_drops_the_built_in_list() {
    for (const char *window : std::initializer_list<const char *>{nullptr, "", "0"}) {
        CHECK(pad_script(nullptr, window) > 0 && pad_held(800) == kStart);
        CHECK(pad_script("", window) == 0 && pad_held(800) == 0);
    }
    for (const char *window : {"1", "yes"}) {
        CHECK(pad_script(nullptr, window) == 0);
        CHECK(pad_held(800) == 0 && pad_held(960) == 0 && pad_held(2500) == 0);
    }
    CHECK(pad_script("800:1:cross", "1") == 1 && pad_held(800) == kCross);
}

/** The script moves the sticks too, and a button or stick of the host goes over it. */
void the_host_joins_the_script() {
    CHECK(pad_script("5:3:cross+lx=32+ry=240") == 1);
    const PadInput before = pad_input(4), during = pad_input(5), after = pad_input(8);
    CHECK(before.buttons == 0 && during.buttons == kCross && after.buttons == 0);
    CHECK(during.axes[2] == 32 && during.axes[1] == 240);
    CHECK(after.axes[2] == kStickCenterByte && after.axes[1] == kStickCenterByte);

    pad_script("20:5:start+l1+lx=40");
    CHECK(pad_input(20).buttons == (kStart | kL1) && pad_input(20).axes[2] == 40);
    pad_host_button(14, true);
    pad_host_axis(2, 12);
    CHECK(pad_input(21).buttons == (kStart | kL1 | kCross) && pad_input(21).axes[2] == 12);
    pad_host_clear();
    CHECK(pad_input(22).buttons == (kStart | kL1) && pad_input(22).axes[2] == 40);
}
} // namespace

int main() {
    test_begin();
    a_script_presses_at_its_fields();
    a_window_drops_the_built_in_list();
    the_host_joins_the_script();
    return test_finish();
}
