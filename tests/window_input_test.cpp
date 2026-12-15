// SPDX-License-Identifier: GPL-3.0-or-later
#include <SDL.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <vector>
#include "ui/options_store.h"
#include "client/in_public.h"

#include "renderer/r_public.h"
using namespace dfs::renderer;
static bool waited;
static OptionsContext page = OptionsContext::Unavailable;
static int returns;
static ReturnToParent options_page(OptionsContext context) {
    if (context != page || context == OptionsContext::Unavailable) return {};
    return [] { page = OptionsContext::Unavailable; ++returns; };
}
bool mc_set_slots(bool, bool) { return true; }

static void key(Uint32 type, SDL_Scancode code) {
    SDL_Event e{}; e.type = type; e.key.type = type; e.key.keysym.scancode = code;
    if (SDL_PushEvent(&e) < 0) std::fprintf(stderr, "SDL_PushEvent: %s\n", SDL_GetError());
}

static void mouse_button(Uint32 type, Uint8 button, int x, int y) {
    SDL_Event event{};
    event.type = type;
    event.button.button = button;
    event.button.x = x;
    event.button.y = y;
    SDL_PushEvent(&event);
}

static void click(Uint8 button, int x, int y) {
    mouse_button(SDL_MOUSEBUTTONDOWN, button, x, y);
    mouse_button(SDL_MOUSEBUTTONUP, button, x, y);
}

static void motion(int x, int y) {
    SDL_Event event{};
    event.type = SDL_MOUSEMOTION;
    event.motion.x = x;
    event.motion.y = y;
    SDL_PushEvent(&event);
}

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "FAIL %d %s\n", __LINE__, #expr); return 1; } } while (0)

static int gameplay_input() {
    configure({[] { return OptionsContext::Unavailable; }, nullptr, 0, mc_set_slots, nullptr});
    SDL_Event focus{};
    focus.type = SDL_WINDOWEVENT;
    focus.window.event = SDL_WINDOWEVENT_FOCUS_GAINED;
    SDL_PushEvent(&focus);
    const int device = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER,
        SDL_CONTROLLER_AXIS_MAX, SDL_CONTROLLER_BUTTON_MAX, 0);
    CHECK(device >= 0 && SDL_IsGameController(device));
    auto *stick = SDL_JoystickOpen(device);
    CHECK(stick);
    pump_input();
    CHECK(SDL_GetRelativeMouseMode());
    static OptionsContext current;
    for (auto context : {OptionsContext::Unavailable, OptionsContext::Main, OptionsContext::Pause}) {
        current = context;
        configure({[] { return current; }, nullptr, 0, mc_set_slots, nullptr});
        key(SDL_KEYDOWN, SDL_SCANCODE_F1);
        pump_input();
        CHECK(!pad_suppressed());
        key(SDL_KEYUP, SDL_SCANCODE_F1);
        SDL_JoystickSetVirtualButton(stick, SDL_CONTROLLER_BUTTON_LEFTSHOULDER, 1);
        SDL_JoystickSetVirtualButton(stick, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, 1);
        pump_input();
        CHECK(!pad_suppressed() && pad_held(0) == 0x0300);
        SDL_JoystickSetVirtualButton(stick, SDL_CONTROLLER_BUTTON_LEFTSHOULDER, 0);
        SDL_JoystickSetVirtualButton(stick, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, 0);
        pump_input();
    }
    current = OptionsContext::Unavailable;
    SDL_JoystickSetVirtualAxis(stick, SDL_CONTROLLER_AXIS_LEFTX, 32767);
    SDL_JoystickSetVirtualAxis(stick, SDL_CONTROLLER_AXIS_LEFTY, -32768);
    SDL_JoystickSetVirtualAxis(stick, SDL_CONTROLLER_AXIS_RIGHTX, -32768);
    SDL_JoystickSetVirtualAxis(stick, SDL_CONTROLLER_AXIS_RIGHTY, 32767);
    SDL_JoystickSetVirtualAxis(stick, SDL_CONTROLLER_AXIS_TRIGGERRIGHT, -8000);
    SDL_JoystickSetVirtualButton(stick, SDL_CONTROLLER_BUTTON_LEFTSHOULDER, 1);
    pump_input();
    CHECK(pad_held(0) == 0x0900);
    CHECK(pad_input(0).axes[0] == 0 && pad_input(0).axes[1] == 255 && pad_input(0).axes[2] == 255 && pad_input(0).axes[3] == 0);
    SDL_JoystickSetVirtualAxis(stick, SDL_CONTROLLER_AXIS_TRIGGERRIGHT, -32768);
    SDL_JoystickSetVirtualAxis(stick, SDL_CONTROLLER_AXIS_TRIGGERLEFT, 32767);
    SDL_JoystickSetVirtualButton(stick, SDL_CONTROLLER_BUTTON_LEFTSHOULDER, 0);
    SDL_JoystickSetVirtualButton(stick, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, 1);
    pump_input();
    CHECK(pad_held(0) == 0x0600);
    SDL_JoystickSetVirtualAxis(stick, SDL_CONTROLLER_AXIS_TRIGGERLEFT, -32768);
    SDL_JoystickSetVirtualButton(stick, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, 0);
    SDL_JoystickSetVirtualButton(stick, SDL_CONTROLLER_BUTTON_A, 1);
    key(SDL_KEYDOWN, SDL_SCANCODE_A);
    key(SDL_KEYDOWN, SDL_SCANCODE_S);
    key(SDL_KEYDOWN, SDL_SCANCODE_R);
    mouse_button(SDL_MOUSEBUTTONDOWN, SDL_BUTTON_LEFT, 0, 0);
    SDL_Event look{};
    look.type = SDL_MOUSEMOTION;
    look.motion.xrel = 32;
    look.motion.yrel = -32;
    SDL_PushEvent(&look);
    pump_input();
    CHECK(pad_held(0) == 0xc800);
    CHECK(pad_input(0).axes[0] == 255 && pad_input(0).axes[1] == 0 && pad_input(0).axes[2] == 0 && pad_input(0).axes[3] == 255);
    SDL_JoystickClose(stick);
    CHECK(SDL_JoystickDetachVirtual(device) == 0);
    key(SDL_KEYUP, SDL_SCANCODE_R);
    mouse_button(SDL_MOUSEBUTTONUP, SDL_BUTTON_LEFT, 0, 0);
    mouse_button(SDL_MOUSEBUTTONDOWN, SDL_BUTTON_RIGHT, 0, 0);
    SDL_Event wheel{};
    wheel.type = SDL_MOUSEWHEEL;
    for (int direction : {1, -1}) {
        wheel.wheel.y = direction;
        SDL_PushEvent(&wheel);
        pump_input();
        CHECK(pad_held(0) == (direction > 0 ? 0x0500 : 0x0600));
        pump_input();
        CHECK(pad_held(0) == 0x0400);
    }
    focus.window.event = SDL_WINDOWEVENT_FOCUS_LOST;
    SDL_PushEvent(&focus);
    pump_input();
    CHECK(!pad_held(0) && !SDL_GetRelativeMouseMode());
    focus.window.event = SDL_WINDOWEVENT_FOCUS_GAINED;
    SDL_PushEvent(&focus);
    pump_input();
    CHECK(!pad_held(0) && SDL_GetRelativeMouseMode());
    mouse_button(SDL_MOUSEBUTTONDOWN, SDL_BUTTON_LEFT, 0, 0);
    pump_input();
    CHECK(pad_held(0) == 0x0800);
    return 0;
}

int main() {
    // The menu saves remapped controls. Never load them into a later test.
    auto path = (std::filesystem::current_path() / "window-input-XXXXXX").string();
    if (!mkdtemp(path.data())) return 2;
    struct Profile {
        std::filesystem::path root;
        ~Profile() { std::filesystem::remove_all(root); }
    } profile_dir{path};
    if (SDL_setenv("XDG_DATA_HOME", path.c_str(), 1) != 0) return 2;

    // The dummy video driver has no OS focus for virtual joystick events.
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (SDL_Init(SDL_INIT_EVENTS | SDL_INIT_GAMECONTROLLER) != 0) return 2;
    key(SDL_KEYDOWN, SDL_SCANCODE_W); key(SDL_KEYDOWN, SDL_SCANCODE_SPACE);
    pump_input();
    int fail = !(pad_input(0).axes[3] == 0 && pad_input(0).axes[2] == 128 && (pad_held(0) & (1u << 14)));
    key(SDL_KEYUP, SDL_SCANCODE_SPACE); key(SDL_KEYUP, SDL_SCANCODE_W); key(SDL_KEYDOWN, SDL_SCANCODE_D);
    key(SDL_KEYDOWN, SDL_SCANCODE_I); key(SDL_KEYDOWN, SDL_SCANCODE_L); key(SDL_KEYDOWN, SDL_SCANCODE_UP);
    pump_input();
    fail |= !(pad_input(0).axes[2] == 255 && pad_input(0).axes[3] == 128 && pad_input(0).axes[0] == 255 && pad_input(0).axes[1] == 0 && !(pad_held(0) & (1u << 14)) && (pad_held(0) & (1u << 4)));
    SDL_Event focus{}; focus.type = SDL_WINDOWEVENT; focus.window.event = SDL_WINDOWEVENT_FOCUS_LOST;
    SDL_PushEvent(&focus);
    pump_input();
    fail |= !(pad_input(0).axes[0] == 128 && pad_input(0).axes[1] == 128 && pad_input(0).axes[2] == 128 && pad_input(0).axes[3] == 128 && pad_held(0) == 0);
    configure({[] { return OptionsContext::Main; }, [](uint64_t) { waited = true; }, 0, mc_set_slots, nullptr});
    const std::vector<uint32_t> frame(640 * 480, 0x00ffffff);
    present({frame, {640, 480}});
    CHECK(gameplay_input() == 0);
    configure({[] { return OptionsContext::Main; }, [](uint64_t) { waited = true; }, 0, mc_set_slots, nullptr, options_page});
    const struct { SDL_Scancode key; unsigned bit; } bindings[] = {
        {SDL_SCANCODE_TAB, 0}, {SDL_SCANCODE_ESCAPE, 3}, {SDL_SCANCODE_P, 3},
        {SDL_SCANCODE_UP, 4}, {SDL_SCANCODE_RIGHT, 5}, {SDL_SCANCODE_DOWN, 6}, {SDL_SCANCODE_LEFT, 7},
        {SDL_SCANCODE_Q, 8}, {SDL_SCANCODE_E, 9}, {SDL_SCANCODE_RSHIFT, 10}, {SDL_SCANCODE_RCTRL, 11},
        {SDL_SCANCODE_V, 12}, {SDL_SCANCODE_C, 13}, {SDL_SCANCODE_BACKSPACE, 13},
        {SDL_SCANCODE_RETURN, 14}, {SDL_SCANCODE_KP_ENTER, 14}, {SDL_SCANCODE_SPACE, 14}, {SDL_SCANCODE_F, 15}};
    for (auto binding : bindings) {
        key(SDL_KEYDOWN, binding.key);
        pump_input();
        CHECK(pad_held(0) == (1u << binding.bit) && !SDL_GetRelativeMouseMode());
        key(SDL_KEYUP, binding.key);
    }
    char *profile = SDL_GetPrefPath("TimeSplitters", "Recomp");
    if (!profile) return 3;
    const std::filesystem::path directory(profile);
    SDL_free(profile);
    page = OptionsContext::Main;
    key(SDL_KEYDOWN, SDL_SCANCODE_DOWN);
    key(SDL_KEYDOWN, SDL_SCANCODE_RETURN);
    key(SDL_KEYDOWN, SDL_SCANCODE_LEFT);
    key(SDL_KEYDOWN, SDL_SCANCODE_ESCAPE);
    key(SDL_KEYDOWN, SDL_SCANCODE_ESCAPE);
    present({frame, {640, 480}});
    CHECK(returns == 1 && page == OptionsContext::Unavailable);
    OptionsStore settings(directory);
    fail |= !settings.load().empty() || settings.effective().master != 95 || !pad_suppressed() || !waited;

    // Start the pause scenario with a fresh SDL event batch.
    SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
    waited = false;
    configure({[] { return OptionsContext::Pause; }, [](uint64_t) { waited = true; }, 0, mc_set_slots, nullptr, options_page});
    focus.window.event = SDL_WINDOWEVENT_FOCUS_GAINED;
    SDL_PushEvent(&focus);
    page = OptionsContext::Pause;
    // The 1280 by 896 drawable uses zoom 3 with a 30 pixel pause margin.
    motion(96, 150);
    click(SDL_BUTTON_RIGHT, 0, 150);
    click(SDL_BUTTON_LEFT, 96, 150);
    SDL_Event stick{};
    stick.type = SDL_CONTROLLERAXISMOTION;
    stick.caxis.axis = SDL_CONTROLLER_AXIS_LEFTX;
    stick.caxis.value = 20000;
    SDL_PushEvent(&stick);
    click(SDL_BUTTON_LEFT, 640, 117);
    motion(640, 117);
    SDL_Event dpad{};
    dpad.type = SDL_CONTROLLERBUTTONDOWN;
    dpad.cbutton.button = SDL_CONTROLLER_BUTTON_DPAD_DOWN;
    SDL_PushEvent(&dpad);
    click(SDL_BUTTON_LEFT, 640, 117);
    motion(640, 117);
    click(SDL_BUTTON_LEFT, 640, 117);
    click(SDL_BUTTON_RIGHT, 96, 117);
    click(SDL_BUTTON_RIGHT, 96, 117);
    present({frame, {640, 480}});
    CHECK(returns == 2 && page == OptionsContext::Unavailable);
    if (!settings.load().empty() || !waited ||
        settings.effective().master != 90 || settings.effective().music != 100) {
        std::fprintf(stderr, "Pause pointer scenario: menu ran %d, master %d, music %d\n",
                     waited, settings.effective().master, settings.effective().music);
        fail = 1;
    }
    // Capture through the live menu and sample the saved bindings without reopening the window.
    SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
    auto press = [](SDL_Scancode scan) { key(SDL_KEYDOWN, scan); key(SDL_KEYUP, scan); };
    page = OptionsContext::Pause;
    for (int page = 0; page < 2; ++page) {
        press(SDL_SCANCODE_DOWN);
        press(SDL_SCANCODE_DOWN);
        press(SDL_SCANCODE_RETURN);
    }
    auto capture = [&] {
        press(SDL_SCANCODE_DOWN);
        press(SDL_SCANCODE_DOWN);
        press(SDL_SCANCODE_RETURN);
    };
    press(SDL_SCANCODE_DOWN);
    capture();
    click(SDL_BUTTON_MIDDLE, 0, 0);
    press(SDL_SCANCODE_UP);
    press(SDL_SCANCODE_UP);
    press(SDL_SCANCODE_RIGHT);
    capture();
    SDL_Event scroll{};
    scroll.type = SDL_MOUSEWHEEL;
    scroll.wheel.y = -1;
    SDL_PushEvent(&scroll);
    for (int i = 0; i < 3; ++i) press(SDL_SCANCODE_UP);
    press(SDL_SCANCODE_RIGHT);
    press(SDL_SCANCODE_DOWN);
    capture();
    SDL_Event trigger{};
    trigger.type = SDL_CONTROLLERAXISMOTION;
    trigger.caxis.axis = SDL_CONTROLLER_AXIS_TRIGGERLEFT;
    trigger.caxis.value = binding::trigger_threshold;
    SDL_PushEvent(&trigger);
    trigger.caxis.axis = SDL_CONTROLLER_AXIS_TRIGGERRIGHT;
    ++trigger.caxis.value;
    SDL_PushEvent(&trigger);
    for (int i = 0; i < 3; ++i) press(SDL_SCANCODE_ESCAPE);
    present({frame, {640, 480}});
    CHECK(returns == 3 && page == OptionsContext::Unavailable);
    CHECK(settings.load().empty());
    CHECK(settings.effective().bindings[0][0][0] == binding::mouse + SDL_BUTTON_MIDDLE);
    CHECK(settings.effective().bindings[0][1][0] == binding::wheel_down);
    CHECK(settings.effective().bindings[1][1][0] == binding::rt);
    configure({[] { return OptionsContext::Unavailable; }, nullptr, 0, mc_set_slots, nullptr});
    // Drain the closing key release and finish the menu's SDL event batch.
    pump_input();
    CHECK(!pad_suppressed() && !pad_held(0) && SDL_GetRelativeMouseMode());
    mouse_button(SDL_MOUSEBUTTONDOWN, SDL_BUTTON_MIDDLE, 0, 0);
    SDL_PushEvent(&scroll);
    pump_input();
    CHECK(pad_held(0) == 0x0203);
    SDL_Quit();
    std::printf("window_input_test: %s\n", fail ? "failed" : "passed");
    return fail ? 1 : 0;
}
