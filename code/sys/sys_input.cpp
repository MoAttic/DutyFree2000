// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_frame.h"
#include "sys_internal.h"
#include "sys_public.h"
#include "sys_time.h"
#ifdef TS_WITH_SDL
#include <SDL3/SDL.h>
#include <algorithm>
#include <stdexcept>
#include <vector>

namespace dfs::sys {
namespace {
/** The most gamepad buttons the pad mask can hold, one bit each. */
constexpr int kMaxMaskButtons = 30;
/** How long a rumble pulse lasts, in milliseconds. */
constexpr uint32_t kRumbleMs = 250;

std::vector<SDL_Gamepad *> g_controllers;

/** Finds the open gamepad at a one based index, or null when there is none. */
SDL_Gamepad *controller(int index) {
    return index > 0 && size_t(index) <= g_controllers.size() ? g_controllers[size_t(index) - 1]
                                                              : nullptr;
}

/** The gamepad types that SDL and MoTech both name. */
constexpr struct {
    SDL_GamepadType sdl;
    MoTechPadType motech;
} kPadTypes[] = {{SDL_GAMEPAD_TYPE_STANDARD, MOTECH_PAD_STANDARD},
                 {SDL_GAMEPAD_TYPE_XBOX360, MOTECH_PAD_XBOX360},
                 {SDL_GAMEPAD_TYPE_XBOXONE, MOTECH_PAD_XBOXONE},
                 {SDL_GAMEPAD_TYPE_PS3, MOTECH_PAD_PS3},
                 {SDL_GAMEPAD_TYPE_PS4, MOTECH_PAD_PS4},
                 {SDL_GAMEPAD_TYPE_PS5, MOTECH_PAD_PS5},
                 {SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO, MOTECH_PAD_NINTENDO_PRO},
                 {SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT, MOTECH_PAD_JOYCON_LEFT},
                 {SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT, MOTECH_PAD_JOYCON_RIGHT},
                 {SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR, MOTECH_PAD_JOYCON_PAIR}};

/** The MoTech type of a gamepad, unknown for a type only SDL names. */
MoTechPadType pad_type(SDL_Gamepad *pad) {
    const SDL_GamepadType type = SDL_GetGamepadType(pad);
    for (const auto &row : kPadTypes) {
        if (row.sdl == type) {
            return row.motech;
        }
    }
    return MOTECH_PAD_UNKNOWN;
}

/** The prompt family of a gamepad, which MoTech finds from its type, its ids and its east label. */
MoTechPromptFamily prompt_family(SDL_Gamepad *pad) {
    const bool east_is_a =
        SDL_GetGamepadButtonLabel(pad, SDL_GAMEPAD_BUTTON_EAST) == SDL_GAMEPAD_BUTTON_LABEL_A;
    MoTechPromptFamily family{};
    if (motech_prompt_detect(pad_type(pad), SDL_GetGamepadVendor(pad), SDL_GetGamepadProduct(pad),
                             east_is_a, &family) != MOTECH_OK) {
        throw std::logic_error("Unknown gamepad type");
    }
    return family;
}

/** Opens a newly added device when it is a gamepad that is not open yet. */
void connect(int device) {
    if (!SDL_IsGamepad(static_cast<SDL_JoystickID>(device))) {
        return;
    }
    for (SDL_Gamepad *existing : g_controllers) {
        if (SDL_GetGamepadID(existing) == static_cast<SDL_JoystickID>(device)) {
            return;
        }
    }
    if (auto *pad = SDL_OpenGamepad(static_cast<SDL_JoystickID>(device))) {
        g_controllers.push_back(pad);
    }
}

/** Closes and forgets the gamepad whose device was removed. */
void disconnect(SDL_JoystickID device) {
    auto match = [&](SDL_Gamepad *pad) { return SDL_GetGamepadID(pad) == device; };
    auto it = std::find_if(g_controllers.begin(), g_controllers.end(), match);
    if (it != g_controllers.end()) {
        SDL_CloseGamepad(*it);
        g_controllers.erase(it);
    }
}

/** Maps the window events, and false when the event is not one of them. */
bool translate_window(const SDL_Event &event, Event &out) {
    switch (event.type) {
    case SDL_EVENT_QUIT:
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        out.type = EventType::Quit;
        return true;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
        out.type = EventType::Focus;
        return true;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        out.type = EventType::Blur;
        return true;
    case SDL_EVENT_WINDOW_MOUSE_LEAVE:
        out.type = EventType::Leave;
        return true;
    case SDL_EVENT_WINDOW_RESIZED:
        out.type = EventType::Resize;
        return true;
    default:
        return false;
    }
}

/** Maps the keyboard events, and false when the event is not one of them. */
bool translate_keyboard(const SDL_Event &event, Event &out) {
    if (event.type == SDL_EVENT_TEXT_INPUT) {
        out.type = EventType::Text;
        out.text = event.text.text;
        return true;
    }
    if (event.type != SDL_EVENT_KEY_DOWN && event.type != SDL_EVENT_KEY_UP) {
        return false;
    }
    out.type = event.type == SDL_EVENT_KEY_DOWN ? EventType::KeyDown : EventType::KeyUp;
    out.code = static_cast<int>(event.key.scancode);
    out.repeat = event.key.repeat;
    return true;
}

/** Tells whether SDL made a mouse event out of a touch. No menu takes one as a click. */
bool from_touch(const SDL_Event &event) {
    if (event.type == SDL_EVENT_MOUSE_MOTION) {
        return event.motion.which == SDL_TOUCH_MOUSEID;
    }
    const bool button =
        event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP;
    return button && event.button.which == SDL_TOUCH_MOUSEID;
}

/** Maps a finger on a touch screen, and false when the event is none. A finger on a trackpad moves
 *  the mouse and is no touch. */
bool translate_touch(const SDL_Event &event, Event &out) {
    using enum EventType;
    EventType type = Other;
    if (event.type == SDL_EVENT_FINGER_DOWN) {
        type = TouchDown;
    } else if (event.type == SDL_EVENT_FINGER_UP) {
        type = TouchUp;
    } else if (event.type == SDL_EVENT_FINGER_CANCELED) {
        type = TouchCancel;
    }
    if (type == Other || SDL_GetTouchDeviceType(event.tfinger.touchID) != SDL_TOUCH_DEVICE_DIRECT) {
        return false;
    }
    // An event holds an int, so the high half of the finger folds into the low one.
    constexpr unsigned kHalfIdBits = 32;
    const uint64_t finger = event.tfinger.fingerID;
    out.type = type;
    out.code = static_cast<int>(static_cast<uint32_t>(finger ^ (finger >> kHalfIdBits)));
    out.dx = event.tfinger.x;
    out.dy = event.tfinger.y;
    return true;
}

/** Maps the mouse events, and false when the event is not one of them. */
bool translate_mouse(const SDL_Event &event, Event &out) {
    using enum EventType;
    if (from_touch(event)) {
        return false;
    }
    switch (event.type) {
    case SDL_EVENT_MOUSE_MOTION:
        out = {Motion,           0, 0, int(event.motion.x), int(event.motion.y), event.motion.xrel,
               event.motion.yrel};
        return true;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        out = {event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ? MouseDown : MouseUp, event.button.button,
               0, int(event.button.x), int(event.button.y)};
        return true;
    case SDL_EVENT_MOUSE_WHEEL: {
        const int direction = event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1 : 1;
        out.type = Wheel;
        out.dx = static_cast<float>(direction * static_cast<int>(event.wheel.x));
        out.dy = static_cast<float>(direction * static_cast<int>(event.wheel.y));
        out.x = int(event.wheel.mouse_x);
        out.y = int(event.wheel.mouse_y);
        return true;
    }
    default:
        return false;
    }
}

/** Maps the gamepad events and keeps the open pad list current, and false when the event is not
 *  one of them. */
bool translate_gamepad(const SDL_Event &event, Event &out) {
    using enum EventType;
    switch (event.type) {
    case SDL_EVENT_GAMEPAD_ADDED:
        connect(static_cast<int>(event.gdevice.which));
        out.type = Devices;
        return true;
    case SDL_EVENT_GAMEPAD_REMOVED:
        disconnect(event.gdevice.which);
        out.type = Devices;
        return true;
    case SDL_EVENT_GAMEPAD_REMAPPED:
        out.type = Remap;
        return true;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        out = {Button, event.gbutton.button};
        return true;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        out = {Axis, event.gaxis.axis, event.gaxis.value};
        return true;
    default:
        return false;
    }
}

/** Maps a reading of a gyro or an accelerometer, and false when the event is not one of them. SDL
 *  reports the axes, the units and the time of the hardware as MoTech takes them. */
bool translate_sensor(const SDL_Event &event, Event &out) {
    const SDL_GamepadSensorEvent &from = event.gsensor;
    if (event.type != SDL_EVENT_GAMEPAD_SENSOR_UPDATE) {
        return false;
    }
    const bool gyro = from.sensor == SDL_SENSOR_GYRO;
    if (!gyro && from.sensor != SDL_SENSOR_ACCEL) {
        return false;
    }
    const auto type = gyro ? MOTECH_INPUT_GYRO : MOTECH_INPUT_ACCEL;
    out.type = EventType::Sensor;
    out.reading = {from.sensor_timestamp,
                   from.which,
                   static_cast<uint32_t>(type),
                   {from.data[0], from.data[1], from.data[2]}};
    return true;
}
} // namespace

/** Names a scan code through SDL, empty for a code outside the table. */
std::string key_name(int code) {
    if (code <= 0 || code >= SDL_SCANCODE_COUNT) {
        return {};
    }
    return SDL_GetScancodeName(static_cast<SDL_Scancode>(code));
}

/** Counts the open gamepads. */
int pad_count() {
    return int(g_controllers.size());
}

/** Describes a gamepad, with empty fields when the index or the joystick is missing. */
PadInfo pad_info(int index) {
    auto *pad = controller(index);
    if (!pad) {
        return {};
    }
    auto *joystick = SDL_GetGamepadJoystick(pad);
    if (!joystick) {
        return {};
    }
    const auto *name = SDL_GetGamepadName(pad);
    return {int(SDL_GetJoystickID(joystick)), prompt_family(pad), name ? name : "Gamepad"};
}

/** Gives the number SDL counts an open gamepad by, zero when the index is missing. */
uint32_t pad_id(int index) {
    auto *pad = controller(index);
    return pad ? SDL_GetGamepadID(pad) : 0;
}

/** Turns both sensors on or off. A gyro whose accelerometer fails to start is stopped again. */
int pad_sensors(uint32_t id, bool enabled) {
    const auto match = [&](SDL_Gamepad *pad) { return SDL_GetGamepadID(pad) == id; };
    const auto it = std::find_if(g_controllers.begin(), g_controllers.end(), match);
    if (it == g_controllers.end()) {
        return MOTECH_ERR_NOT_FOUND;
    }
    if (!SDL_GamepadHasSensor(*it, SDL_SENSOR_GYRO)) {
        return MOTECH_ERR_UNSUPPORTED;
    }
    if (!SDL_SetGamepadSensorEnabled(*it, SDL_SENSOR_GYRO, enabled)) {
        return MOTECH_ERR_IO;
    }
    if (!SDL_GamepadHasSensor(*it, SDL_SENSOR_ACCEL) ||
        SDL_SetGamepadSensorEnabled(*it, SDL_SENSOR_ACCEL, enabled)) {
        return MOTECH_OK;
    }
    if (enabled) {
        (void)SDL_SetGamepadSensorEnabled(*it, SDL_SENSOR_GYRO, false);
    }
    return MOTECH_ERR_IO;
}

/** Reads every button and axis of a gamepad, all zero when the index is missing. */
PadState pad_state(int index) {
    PadState state{};
    auto *pad = controller(index);
    if (!pad) {
        return state;
    }
    static_assert(SDL_GAMEPAD_BUTTON_COUNT <= kMaxMaskButtons);
    for (unsigned i = 0; i < static_cast<unsigned>(SDL_GAMEPAD_BUTTON_COUNT); ++i) {
        if (SDL_GetGamepadButton(pad, static_cast<SDL_GamepadButton>(i))) {
            state.buttons |= 1u << i;
        }
    }
    for (int i = 0; i < SDL_GAMEPAD_AXIS_COUNT; ++i) {
        state.axes[size_t(i)] = SDL_GetGamepadAxis(pad, static_cast<SDL_GamepadAxis>(i));
    }
    return state;
}

/** Pulses a gamepad motor pair for a quarter second. */
bool rumble(int index, uint16_t low, uint16_t high) {
    auto *pad = controller(index);
    return pad && SDL_RumbleGamepad(pad, low, high, kRumbleMs);
}

/** Takes one event from SDL, feeds the shared input and audio layers, and maps it. */
bool next_event(Event &out, bool wait) {
    SDL_Event event;
    if (!(wait ? SDL_WaitEventTimeout(&event, menu_event_wait_ms()) : SDL_PollEvent(&event))) {
        out = {};
        if (wait) {
            out.type = EventType::Timeout;
        } else {
            g_input_polled_ns.store(monotonic_ns(), std::memory_order_relaxed);
        }
        return wait;
    }
    audio_event(event);
    out = {};
    // An event no table knows stays EventType::Other.
    const bool keyed = translate_window(event, out) || translate_keyboard(event, out);
    const bool pointed = keyed || translate_mouse(event, out) || translate_touch(event, out);
    (void)(pointed || translate_gamepad(event, out) || translate_sensor(event, out));
    return true;
}
} // namespace dfs::sys
#else
/** Names no key on a host without a keyboard layer. */
std::string dfs::sys::key_name(int) {
    return {};
}
#endif
