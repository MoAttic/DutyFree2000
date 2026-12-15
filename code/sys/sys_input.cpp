// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_public.h"
#ifdef TS_WITH_SDL
#include <SDL.h>
#include <algorithm>
#include <vector>

namespace dfs::sys {
std::string key_name(int code) {
    if (code <= 0 || code >= SDL_NUM_SCANCODES) return {};
    return SDL_GetScancodeName(static_cast<SDL_Scancode>(code));
}

static std::vector<SDL_GameController *> g_controllers;
static SDL_GameController *controller(int index) {
    return index > 0 && size_t(index) <= g_controllers.size() ? g_controllers[index - 1] : nullptr;
}

static PadType pad_type(SDL_GameController *pad) {
    switch (SDL_GameControllerGetType(pad)) {
    case SDL_CONTROLLER_TYPE_XBOX360:
    case SDL_CONTROLLER_TYPE_XBOXONE: return PadType::Xbox;
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO:
#if SDL_VERSION_ATLEAST(2, 24, 0)
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
#endif
        return PadType::Switch;
    case SDL_CONTROLLER_TYPE_PS4: return PadType::PS4;
    case SDL_CONTROLLER_TYPE_PS5: return PadType::PS5;
    case SDL_CONTROLLER_TYPE_PS3: return PadType::PS3;
    default: return PadType::Unknown;
    }
}

static void connect(int device) {
    if (SDL_IsGameController(device))
        if (auto *pad = SDL_GameControllerOpen(device)) g_controllers.push_back(pad);
}

int pad_count() { return int(g_controllers.size()); }

PadInfo pad_info(int index) {
    auto *pad = controller(index);
    auto *joystick = SDL_GameControllerGetJoystick(pad);
    char guid[33];
    SDL_JoystickGetGUIDString(SDL_JoystickGetGUID(joystick), guid, sizeof guid);
    const auto *name = SDL_GameControllerName(pad);
    return {SDL_JoystickInstanceID(joystick), pad_type(pad), guid, name ? name : "Gamepad"};
}

PadState pad_state(int index) {
    PadState state{};
    if (auto *pad = controller(index)) {
        static_assert(SDL_CONTROLLER_BUTTON_MAX <= 30);
        for (int i = 0; i < SDL_CONTROLLER_BUTTON_MAX; ++i)
            if (SDL_GameControllerGetButton(pad, static_cast<SDL_GameControllerButton>(i)))
                state.buttons |= 1u << i;
        for (int i = 0; i < SDL_CONTROLLER_AXIS_MAX; ++i)
            state.axes[i] = SDL_GameControllerGetAxis(pad, static_cast<SDL_GameControllerAxis>(i));
    }
    return state;
}

bool rumble(int index, uint16_t low, uint16_t high) {
    auto *pad = controller(index);
    return pad && SDL_GameControllerRumble(pad, low, high, 250) == 0;
}

void cursor(bool visible) { SDL_ShowCursor(visible ? SDL_ENABLE : SDL_DISABLE); }
void relative_mouse(bool enabled) {
    if (window_open() && bool(SDL_GetRelativeMouseMode()) != enabled)
        SDL_SetRelativeMouseMode(enabled ? SDL_TRUE : SDL_FALSE);
}

bool next_event(Event &out, bool wait) {
    SDL_Event event;
    if (!(wait ? SDL_WaitEvent(&event) : SDL_PollEvent(&event))) return false;
    using enum EventType;
    out = {};
    switch (event.type) {
    case SDL_QUIT: out.type = Quit; break;
    case SDL_WINDOWEVENT:
        switch (event.window.event) {
        case SDL_WINDOWEVENT_FOCUS_GAINED: out.type = Focus; break;
        case SDL_WINDOWEVENT_FOCUS_LOST: out.type = Blur; break;
        case SDL_WINDOWEVENT_LEAVE: out.type = Leave; break;
        case SDL_WINDOWEVENT_SIZE_CHANGED: out.type = Resize; break;
        }
        break;
    case SDL_KEYDOWN: case SDL_KEYUP:
        out.type = event.type == SDL_KEYDOWN ? KeyDown : KeyUp;
        out.code = event.key.keysym.scancode;
        out.repeat = event.key.repeat;
        break;
    case SDL_MOUSEMOTION:
        out = {Motion, 0, 0, event.motion.x, event.motion.y, event.motion.xrel, event.motion.yrel};
        break;
    case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP:
        out = {event.type == SDL_MOUSEBUTTONDOWN ? MouseDown : MouseUp,
               event.button.button, 0, event.button.x, event.button.y};
        break;
    case SDL_MOUSEWHEEL: {
        const int direction = event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1 : 1;
        out.type = Wheel;
        out.dx = direction * event.wheel.x;
        out.dy = direction * event.wheel.y;
#if SDL_VERSION_ATLEAST(2, 26, 0)
        out.x = event.wheel.mouseX;
        out.y = event.wheel.mouseY;
#else
        SDL_GetMouseState(&out.x, &out.y);
#endif
        break;
    }
    case SDL_CONTROLLERDEVICEADDED:
        connect(event.cdevice.which);
        out.type = Devices;
        break;
    case SDL_CONTROLLERDEVICEREMOVED: {
        auto match = [&](SDL_GameController *pad) {
            return SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad)) == event.cdevice.which;
        };
        auto it = std::find_if(g_controllers.begin(), g_controllers.end(), match);
        if (it != g_controllers.end()) {
            SDL_GameControllerClose(*it);
            g_controllers.erase(it);
        }
        out.type = Devices;
        break;
    }
    case SDL_CONTROLLERDEVICEREMAPPED: out.type = Remap; break;
    case SDL_CONTROLLERBUTTONDOWN: out = {Button, event.cbutton.button}; break;
    case SDL_CONTROLLERAXISMOTION: out = {Axis, event.caxis.axis, event.caxis.value}; break;
    }
    return true;
}
}
#else
std::string dfs::sys::key_name(int) { return {}; }
#endif
