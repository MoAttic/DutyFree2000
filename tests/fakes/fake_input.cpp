// SPDX-License-Identifier: GPL-3.0-or-later
// Stands in for the input and the window size of the SDL host. The test executable defines the
// symbols, so the linker never pulls the real ones from the library.
#include "fake_input.h"
#include <stdexcept>

namespace dfs::test {
FakeInput &fake_input() {
    static FakeInput input;
    return input;
}
} // namespace dfs::test

namespace {
dfs::test::FakeInput &g_host = dfs::test::fake_input();
} // namespace

namespace dfs::sys {
bool next_event(Event &event, bool wait) {
    event = {};
    if (!g_host.events.empty()) {
        event = g_host.events.front();
        g_host.events.pop_front();
        return true;
    }
    return wait && !g_host.queue_broken;
}
int pad_count() {
    return int(g_host.pads.size());
}
uint32_t pad_id(int index) {
    return index > 0 ? uint32_t(g_host.infos.at(size_t(index) - 1).id) : 0;
}
int pad_sensors(uint32_t id, bool enabled) {
    ++g_host.switched;
    if (enabled) {
        g_host.sensing.insert(id);
    } else {
        g_host.sensing.erase(id);
    }
    return MOTECH_OK;
}
PadState pad_state(int index) {
    return g_host.pads.at(size_t(index) - 1);
}
PadInfo pad_info(int index) {
    return g_host.infos.at(size_t(index) - 1);
}
bool rumble(int index, uint16_t low, uint16_t high) {
    g_host.rumbles.push_back(std::to_string(index) + " " + std::to_string(low) + " " +
                             std::to_string(high));
    return true;
}
std::string key_name(int code) {
    return "key" + std::to_string(code);
}
void cursor(bool visible) {
    g_host.cursor_shown = visible;
}
void relative_mouse(bool enabled) {
    g_host.mouse_captured = enabled;
}
void text_input(bool enabled) {
    g_host.text_input = enabled;
}
// A 1280 by 896 drawable has 4 pixels to a field line and a menu column that starts at x 42.
Display display() {
    return {{1280, 896}, 0, false};
}
// The window on the glass, whose sides a quarter turn swaps.
Size window_size() {
    return turned_size({1280, 896}, screen_turns());
}
} // namespace dfs::sys
