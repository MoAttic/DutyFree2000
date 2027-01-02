// SPDX-License-Identifier: GPL-3.0-or-later
// The window events and the gamepads of dfs::sys held in memory. fake_input.cpp takes the place of
// the SDL input in a unit test, so no test that links it uses a window or a device.
#pragma once
#include "sys/sys_public.h"
#include <cstdint>
#include <deque>
#include <set>
#include <string>
#include <vector>

namespace dfs::test {
/** The host as the input layer sees it. */
struct FakeInput {
    std::deque<dfs::sys::Event> events;
    std::vector<dfs::sys::PadState> pads;
    std::vector<dfs::sys::PadInfo> infos;
    bool mouse_captured = false;
    bool cursor_shown = false;
    bool text_input = false;
    bool queue_broken = false;
    std::vector<std::string> rumbles;
    /** The gamepads whose sensors run, and how often one was started or stopped. */
    std::set<uint32_t> sensing;
    int switched = 0;
};
/** The one faked host of the test. */
FakeInput &fake_input();
} // namespace dfs::test
