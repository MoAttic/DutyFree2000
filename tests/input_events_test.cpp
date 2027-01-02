// SPDX-License-Identifier: GPL-3.0-or-later
// The SDL input seam against a faked SDL: each host event becomes one sys event, gamepads are
// opened once and closed once, and their state and prompts are read through. No SDL library, window
// or device.
#include "dfs_check.h"
#include "sys/sys_frame.h"
#include "sys/sys_internal.h"
#include "sys/sys_public.h"
#include <SDL3/SDL.h>
#include <deque>
#include <set>
#include <string>
#include <vector>

namespace {
/** The faked event queue and gamepads. A device id is also the joystick id. */
struct FakeSdl {
    std::deque<SDL_Event> events;
    std::set<SDL_JoystickID> gamepads{4, 5};
    std::vector<SDL_JoystickID> opened, closed;
    int waited_ms = 0;
    int audio_events = 0;
    uint16_t low = 0, high = 0;
    /** The gamepads with a gyro and with an accelerometer, the sensors that run, and the one that
     *  refuses to. */
    std::set<SDL_JoystickID> gyros{4}, accels{4};
    std::set<std::pair<SDL_JoystickID, SDL_SensorType>> running;
    SDL_SensorType broken = SDL_SENSOR_INVALID;
};
FakeSdl g_sdl;

SDL_Gamepad *handle_of(SDL_JoystickID id) {
    return reinterpret_cast<SDL_Gamepad *>(uintptr_t(id));
}
SDL_JoystickID id_of(SDL_Gamepad *pad) {
    return SDL_JoystickID(reinterpret_cast<uintptr_t>(pad));
}
} // namespace

namespace dfs::sys {
uint64_t monotonic_ns() {
    return 1234;
}
void audio_event(const SDL_Event &) {
    ++g_sdl.audio_events;
}
} // namespace dfs::sys

bool SDL_PollEvent(SDL_Event *event) {
    if (g_sdl.events.empty())
        return false;
    *event = g_sdl.events.front();
    g_sdl.events.pop_front();
    return true;
}
bool SDL_WaitEventTimeout(SDL_Event *event, Sint32 ms) {
    g_sdl.waited_ms = ms;
    return SDL_PollEvent(event);
}
bool SDL_IsGamepad(SDL_JoystickID id) {
    return g_sdl.gamepads.count(id) != 0;
}
SDL_Gamepad *SDL_OpenGamepad(SDL_JoystickID id) {
    g_sdl.opened.push_back(id);
    return handle_of(id);
}
void SDL_CloseGamepad(SDL_Gamepad *pad) {
    g_sdl.closed.push_back(id_of(pad));
}
SDL_JoystickID SDL_GetGamepadID(SDL_Gamepad *pad) {
    return id_of(pad);
}
SDL_Joystick *SDL_GetGamepadJoystick(SDL_Gamepad *pad) {
    return reinterpret_cast<SDL_Joystick *>(pad);
}
SDL_JoystickID SDL_GetJoystickID(SDL_Joystick *joystick) {
    return SDL_JoystickID(reinterpret_cast<uintptr_t>(joystick));
}
const char *SDL_GetGamepadName(SDL_Gamepad *pad) {
    return id_of(pad) == 4 ? "First" : nullptr;
}
SDL_GamepadType SDL_GetGamepadType(SDL_Gamepad *) {
    return SDL_GAMEPAD_TYPE_PS5;
}
SDL_GamepadButtonLabel SDL_GetGamepadButtonLabel(SDL_Gamepad *, SDL_GamepadButton) {
    return SDL_GAMEPAD_BUTTON_LABEL_CIRCLE;
}
Uint16 SDL_GetGamepadVendor(SDL_Gamepad *) {
    return 0x054c;
}
Uint16 SDL_GetGamepadProduct(SDL_Gamepad *) {
    return 0x0ce6;
}
bool SDL_GetGamepadButton(SDL_Gamepad *, SDL_GamepadButton button) {
    return button == SDL_GAMEPAD_BUTTON_EAST;
}
Sint16 SDL_GetGamepadAxis(SDL_Gamepad *, SDL_GamepadAxis axis) {
    return Sint16(100 + int(axis));
}
bool SDL_RumbleGamepad(SDL_Gamepad *, Uint16 low, Uint16 high, Uint32) {
    g_sdl.low = low;
    g_sdl.high = high;
    return true;
}
bool SDL_GamepadHasSensor(SDL_Gamepad *pad, SDL_SensorType type) {
    return (type == SDL_SENSOR_GYRO ? g_sdl.gyros : g_sdl.accels).contains(id_of(pad));
}
bool SDL_SetGamepadSensorEnabled(SDL_Gamepad *pad, SDL_SensorType type, bool enabled) {
    if (type == g_sdl.broken)
        return false;
    if (enabled)
        g_sdl.running.insert({id_of(pad), type});
    else
        g_sdl.running.erase({id_of(pad), type});
    return true;
}
const char *SDL_GetScancodeName(SDL_Scancode code) {
    return code == SDL_SCANCODE_W ? "W" : "?";
}
// Device 1 is a touch screen and any other a trackpad.
SDL_TouchDeviceType SDL_GetTouchDeviceType(SDL_TouchID touch) {
    return touch == 1 ? SDL_TOUCH_DEVICE_DIRECT : SDL_TOUCH_DEVICE_INDIRECT_ABSOLUTE;
}

namespace {
using dfs::sys::Event;
using dfs::sys::EventType;

/** Puts one SDL event on the queue and takes what the seam makes of it. */
Event translated(SDL_Event in) {
    g_sdl.events.push_back(in);
    Event out;
    CHECK(dfs::sys::next_event(out, false));
    return out;
}
SDL_Event of(Uint32 type) {
    SDL_Event event{};
    event.type = type;
    return event;
}
SDL_Event device(Uint32 type, SDL_JoystickID which) {
    SDL_Event event = of(type);
    event.gdevice.which = which;
    return event;
}

void window_key_and_mouse_events_are_mapped() {
    CHECK(translated(of(SDL_EVENT_QUIT)).type == EventType::Quit);
    CHECK(translated(of(SDL_EVENT_WINDOW_CLOSE_REQUESTED)).type == EventType::Quit);
    CHECK(translated(of(SDL_EVENT_WINDOW_FOCUS_GAINED)).type == EventType::Focus);
    CHECK(translated(of(SDL_EVENT_WINDOW_FOCUS_LOST)).type == EventType::Blur);
    CHECK(translated(of(SDL_EVENT_WINDOW_MOUSE_LEAVE)).type == EventType::Leave);
    CHECK(translated(of(SDL_EVENT_WINDOW_RESIZED)).type == EventType::Resize);
    CHECK(translated(of(SDL_EVENT_USER)).type == EventType::Other);
    SDL_Event typed = of(SDL_EVENT_TEXT_INPUT);
    typed.text.text = "ab";
    CHECK(translated(typed).type == EventType::Text && translated(typed).text == "ab");
    SDL_Event key = of(SDL_EVENT_KEY_DOWN);
    key.key.scancode = SDL_SCANCODE_W;
    key.key.repeat = true;
    Event out = translated(key);
    CHECK(out.type == EventType::KeyDown && out.code == SDL_SCANCODE_W && out.repeat);
    key.type = SDL_EVENT_KEY_UP;
    CHECK(translated(key).type == EventType::KeyUp);
    SDL_Event motion = of(SDL_EVENT_MOUSE_MOTION);
    motion.motion.x = 30;
    motion.motion.y = 40;
    motion.motion.xrel = -0.25f;
    motion.motion.yrel = 3.5f;
    out = translated(motion);
    CHECK(out.type == EventType::Motion && out.x == 30 && out.y == 40 && out.dx == -0.25f &&
          out.dy == 3.5f);
    SDL_Event button = of(SDL_EVENT_MOUSE_BUTTON_DOWN);
    button.button.button = 3;
    button.button.x = 5;
    button.button.y = 6;
    out = translated(button);
    CHECK(out.type == EventType::MouseDown && out.code == 3 && out.x == 5 && out.y == 6);
    button.type = SDL_EVENT_MOUSE_BUTTON_UP;
    CHECK(translated(button).type == EventType::MouseUp);
    SDL_Event wheel = of(SDL_EVENT_MOUSE_WHEEL);
    wheel.wheel.y = 1;
    CHECK(translated(wheel).dy == 1);
    wheel.wheel.direction = SDL_MOUSEWHEEL_FLIPPED;
    CHECK(translated(wheel).dy == -1);
    CHECK(g_sdl.audio_events > 0);
}

/** A finger on a screen is a touch and never a click, also when SDL makes a mouse event of it. */
void touches_are_mapped_and_make_no_click() {
    SDL_Event finger = of(SDL_EVENT_FINGER_DOWN);
    finger.tfinger.touchID = 1;
    finger.tfinger.fingerID = 7;
    finger.tfinger.x = 0.25f;
    finger.tfinger.y = 0.5f;
    Event out = translated(finger);
    CHECK(out.type == EventType::TouchDown && out.code == 7 && out.dx == 0.25f && out.dy == 0.5f);
    finger.type = SDL_EVENT_FINGER_UP;
    CHECK(translated(finger).type == EventType::TouchUp);
    finger.type = SDL_EVENT_FINGER_CANCELED;
    CHECK(translated(finger).type == EventType::TouchCancel);
    finger.type = SDL_EVENT_FINGER_MOTION;
    CHECK(translated(finger).type == EventType::Other);
    finger.type = SDL_EVENT_FINGER_DOWN;
    finger.tfinger.touchID = 2;
    CHECK(translated(finger).type == EventType::Other);
    SDL_Event motion = of(SDL_EVENT_MOUSE_MOTION);
    motion.motion.which = SDL_TOUCH_MOUSEID;
    CHECK(translated(motion).type == EventType::Other);
    for (const Uint32 type : {SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP}) {
        SDL_Event button = of(type);
        button.button.which = SDL_TOUCH_MOUSEID;
        CHECK(translated(button).type == EventType::Other);
    }
}

void an_empty_queue_waits_one_field_or_marks_the_poll() {
    Event out;
    dfs::sys::g_input_polled_ns.store(0);
    CHECK(!dfs::sys::next_event(out, false));
    CHECK(dfs::sys::g_input_polled_ns.load() == 1234);
    CHECK(dfs::sys::next_event(out, true));
    CHECK(out.type == EventType::Timeout && g_sdl.waited_ms == 17);
}

void a_gamepad_is_opened_once_and_read_through() {
    CHECK(dfs::sys::pad_info(0).name.empty() && dfs::sys::pad_info(99).name.empty());
    CHECK(translated(device(SDL_EVENT_GAMEPAD_ADDED, 4)).type == EventType::Devices);
    translated(device(SDL_EVENT_GAMEPAD_ADDED, 4)); // a duplicate adds no second entry
    translated(device(SDL_EVENT_GAMEPAD_ADDED, 9)); // not a gamepad
    translated(device(SDL_EVENT_GAMEPAD_ADDED, 5));
    CHECK(dfs::sys::pad_count() == 2);
    CHECK((g_sdl.opened == std::vector<SDL_JoystickID>{4, 5}));
    const dfs::sys::PadInfo first = dfs::sys::pad_info(1);
    CHECK(first.id == 4 && first.name == "First" && first.family == MOTECH_PROMPT_PLAYSTATION);
    CHECK(dfs::sys::pad_info(2).name == "Gamepad");
    const dfs::sys::PadState state = dfs::sys::pad_state(1);
    CHECK(state.buttons == 1u << SDL_GAMEPAD_BUTTON_EAST && state.axes[0] == 100 &&
          state.axes[5] == 105);
    CHECK(dfs::sys::pad_state(3).buttons == 0);
    CHECK(dfs::sys::rumble(1, 10, 20) && g_sdl.low == 10 && g_sdl.high == 20);
    CHECK(!dfs::sys::rumble(3, 1, 1));
    CHECK(translated(device(SDL_EVENT_GAMEPAD_REMOVED, 4)).type == EventType::Devices);
    CHECK((g_sdl.closed == std::vector<SDL_JoystickID>{4}) && dfs::sys::pad_count() == 1);
    CHECK(translated(of(SDL_EVENT_GAMEPAD_REMAPPED)).type == EventType::Remap);
    SDL_Event press = of(SDL_EVENT_GAMEPAD_BUTTON_DOWN);
    press.gbutton.button = SDL_GAMEPAD_BUTTON_SOUTH;
    Event out = translated(press);
    CHECK(out.type == EventType::Button && out.code == SDL_GAMEPAD_BUTTON_SOUTH);
    SDL_Event axis = of(SDL_EVENT_GAMEPAD_AXIS_MOTION);
    axis.gaxis.axis = SDL_GAMEPAD_AXIS_LEFTY;
    axis.gaxis.value = -7;
    out = translated(axis);
    CHECK(out.type == EventType::Axis && out.code == SDL_GAMEPAD_AXIS_LEFTY && out.value == -7);
}

/** The readings keep the time, the gamepad and the axes of SDL. Other sensors are no reading. */
void sensor_readings_are_mapped() {
    SDL_Event in = of(SDL_EVENT_GAMEPAD_SENSOR_UPDATE);
    in.gsensor.which = 5;
    in.gsensor.sensor = SDL_SENSOR_GYRO;
    in.gsensor.sensor_timestamp = 123456789;
    in.gsensor.data[0] = 1;
    in.gsensor.data[1] = -2;
    in.gsensor.data[2] = 3;
    Event out = translated(in);
    CHECK(out.type == EventType::Sensor && out.reading.type == MOTECH_INPUT_GYRO);
    CHECK(out.reading.timestamp_ns == 123456789 && out.reading.device_id == 5);
    CHECK(out.reading.value.x == 1 && out.reading.value.y == -2 && out.reading.value.z == 3);
    in.gsensor.sensor = SDL_SENSOR_ACCEL;
    CHECK(translated(in).reading.type == MOTECH_INPUT_ACCEL);
    in.gsensor.sensor = SDL_SENSOR_GYRO_L;
    CHECK(translated(in).type == EventType::Other);
}

/** Both sensors start and stop together, and a gamepad without a gyro says so. */
void gamepad_sensors_are_switched() {
    using dfs::sys::pad_sensors;
    translated(device(SDL_EVENT_GAMEPAD_ADDED, 4));
    CHECK(dfs::sys::pad_id(0) == 0 && dfs::sys::pad_id(1) == 5 && dfs::sys::pad_id(2) == 4);
    CHECK(pad_sensors(6, true) == MOTECH_ERR_NOT_FOUND);
    CHECK(pad_sensors(5, true) == MOTECH_ERR_UNSUPPORTED && g_sdl.running.empty());
    CHECK(pad_sensors(4, true) == MOTECH_OK && g_sdl.running.size() == 2);
    CHECK(pad_sensors(4, false) == MOTECH_OK && g_sdl.running.empty());
    g_sdl.broken = SDL_SENSOR_ACCEL;
    CHECK(pad_sensors(4, true) == MOTECH_ERR_IO && g_sdl.running.empty());
    g_sdl.accels.clear();
    CHECK(pad_sensors(4, true) == MOTECH_OK && g_sdl.running.size() == 1);
    g_sdl.broken = SDL_SENSOR_GYRO;
    CHECK(pad_sensors(4, true) == MOTECH_ERR_IO);
}

void scan_codes_are_named_inside_the_table() {
    CHECK(dfs::sys::key_name(SDL_SCANCODE_W) == "W");
    CHECK(dfs::sys::key_name(0).empty() && dfs::sys::key_name(SDL_SCANCODE_COUNT).empty());
}
} // namespace

int main() {
    test_begin();
    window_key_and_mouse_events_are_mapped();
    touches_are_mapped_and_make_no_click();
    an_empty_queue_waits_one_field_or_marks_the_poll();
    a_gamepad_is_opened_once_and_read_through();
    sensor_readings_are_mapped();
    gamepad_sensors_are_switched();
    scan_codes_are_named_inside_the_table();
    return test_finish();
}
