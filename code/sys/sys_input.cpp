// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_public.h"
#include "sys_time.h"
#ifdef TS_WITH_SDL
#include <algorithm>
#include <shimmy/runtime.h>
#include <vector>

namespace dfs::sys {
std::string key_name(int code) {
    if (code <= 0 || code >= SDL_SCANCODE_COUNT)
        return {};
    return SDL_GetScancodeName(static_cast<SDL_Scancode>(code));
}

static std::vector<SDL_Gamepad *> g_controllers;
static SDL_Gamepad *controller(int index) {
    return index > 0 && size_t(index) <= g_controllers.size() ? g_controllers[index - 1] : nullptr;
}

static PadType pad_type(SDL_Gamepad *pad) {
    switch (SDL_GetGamepadType(pad)) {
    case SDL_GAMEPAD_TYPE_XBOX360:
    case SDL_GAMEPAD_TYPE_XBOXONE:
        return PadType::Xbox;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
        return PadType::Switch;
    case SDL_GAMEPAD_TYPE_PS4:
        return PadType::PS4;
    case SDL_GAMEPAD_TYPE_PS5:
        return PadType::PS5;
    case SDL_GAMEPAD_TYPE_PS3:
        return PadType::PS3;
    default:
        return PadType::Unknown;
    }
}

static void connect(int device) {
    if (!SDL_IsGamepad(device))
        return;
    for (SDL_Gamepad *existing : g_controllers)
        if (SDL_GetGamepadID(existing) == static_cast<SDL_JoystickID>(device))
            return;
    if (auto *pad = SDL_OpenGamepad(device))
        g_controllers.push_back(pad);
}

int pad_count() {
    return int(g_controllers.size());
}

PadInfo pad_info(int index) {
    auto *pad = controller(index);
    if (!pad)
        return {};
    auto *joystick = SDL_GetGamepadJoystick(pad);
    if (!joystick)
        return {};
    char guid[33];
    SDL_GUIDToString(SDL_GetJoystickGUID(joystick), guid, sizeof guid);
    const auto *name = SDL_GetGamepadName(pad);
    return {int(SDL_GetJoystickID(joystick)), pad_type(pad), guid, name ? name : "Gamepad"};
}

PadState pad_state(int index) {
    PadState state{};
    if (auto *pad = controller(index)) {
        static_assert(SDL_GAMEPAD_BUTTON_COUNT <= 30);
        for (int i = 0; i < SDL_GAMEPAD_BUTTON_COUNT; ++i)
            if (SDL_GetGamepadButton(pad, static_cast<SDL_GamepadButton>(i)))
                state.buttons |= 1u << i;
        for (int i = 0; i < SDL_GAMEPAD_AXIS_COUNT; ++i)
            state.axes[i] = SDL_GetGamepadAxis(pad, static_cast<SDL_GamepadAxis>(i));
    }
    return state;
}

bool rumble(int index, uint16_t low, uint16_t high) {
    auto *pad = controller(index);
    return pad && SDL_RumbleGamepad(pad, low, high, 250);
}

static ShimmyInput input{};
void audio_event(const SDL_Event &event);

bool next_event(Event &out, bool wait) {
    SDL_Event event;
    if (!(wait ? SDL_WaitEventTimeout(&event, menu_event_wait_ms()) : SDL_PollEvent(&event))) {
        out = {};
        if (wait)
            out.type = EventType::Timeout;
        return wait;
    }
    shimmy_input_event(&input, &event);
    audio_event(event);
    using enum EventType;
    out = {};
    switch (event.type) {
    case SDL_EVENT_QUIT:
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        out.type = Quit;
        break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
        out.type = Focus;
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        out.type = Blur;
        break;
    case SDL_EVENT_WINDOW_MOUSE_LEAVE:
        out.type = Leave;
        break;
    case SDL_EVENT_WINDOW_RESIZED:
        out.type = Resize;
        break;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        out.type = event.type == SDL_EVENT_KEY_DOWN ? KeyDown : KeyUp;
        out.code = event.key.scancode;
        out.repeat = event.key.repeat;
        break;
    case SDL_EVENT_MOUSE_MOTION:
        out = {Motion,
               0,
               0,
               int(input.x),
               int(input.y),
               int(event.motion.xrel),
               int(event.motion.yrel)};
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        out = {event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ? MouseDown : MouseUp, event.button.button,
               0, int(event.button.x), int(event.button.y)};
        break;
    case SDL_EVENT_MOUSE_WHEEL: {
        const int direction = event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1 : 1;
        out.type = Wheel;
        out.dx = direction * event.wheel.x;
        out.dy = direction * event.wheel.y;
        out.x = int(event.wheel.mouse_x);
        out.y = int(event.wheel.mouse_y);
        break;
    }
    case SDL_EVENT_GAMEPAD_ADDED:
        connect(event.gdevice.which);
        out.type = Devices;
        break;
    case SDL_EVENT_GAMEPAD_REMOVED: {
        auto match = [&](SDL_Gamepad *pad) { return SDL_GetGamepadID(pad) == event.gdevice.which; };
        auto it = std::find_if(g_controllers.begin(), g_controllers.end(), match);
        if (it != g_controllers.end()) {
            SDL_CloseGamepad(*it);
            g_controllers.erase(it);
        }
        out.type = Devices;
        break;
    }
    case SDL_EVENT_GAMEPAD_REMAPPED:
        out.type = Remap;
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        out = {Button, event.gbutton.button};
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        out = {Axis, event.gaxis.axis, event.gaxis.value};
        break;
    }
    return true;
}
} // namespace dfs::sys
#else
std::string dfs::sys::key_name(int) {
    return {};
}
#endif
