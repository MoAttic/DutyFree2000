// SPDX-License-Identifier: GPL-3.0-or-later
#include "client/in_events.h"
#include "client/in_public.h"
#include "sys/sys_gpu.h"
#include "sys/sys_overlay.h"
#include "sys/sys_public.h"
#include "ui/options_store.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <shimmy/runtime.h>
#include <stdexcept>
#include <string>
#include <vector>

#include "renderer/r_public.h"
using namespace dfs::renderer;
static bool waited;
static OptionsContext page = OptionsContext::Unavailable;
static int returns;
static ReturnToParent options_page(OptionsContext context) {
    if (context != page || context == OptionsContext::Unavailable)
        return {};
    return [] {
        page = OptionsContext::Unavailable;
        ++returns;
    };
}
bool mc_set_slots(bool, bool) {
    return true;
}

// The smallest game module that hands the input of the engine to the guest pads.
static const MoTechGameModApi &input_mod() {
    static const MoTechGameModApi api = [] {
        MoTechGameModApi out{};
        out.table = MOTECH_TABLE_HEADER(MoTechGameModApi);
        out.init = [](void *, const MoTechHost *) -> int { return MOTECH_OK; };
        out.shutdown = [](void *) {};
        out.tick = [](void *, double) { binding::pads().commit(); };
        out.render = [](void *, double) {};
        out.on_input = [](void *, const MoTechInputEvent *event) {
            binding::pads().handle(*event);
        };
        out.reseed = [](void *, uint64_t) {};
        out.state = [](void *, MoTechStateSet *set) -> int {
            *set = {};
            return MOTECH_OK;
        };
        out.on_event = [](void *, const MoTechTickEvent *) {};
        return out;
    }();
    return api;
}

static std::shared_ptr<dfs::Engine> g_engine;

// One turn of the main loop: the events first, then the tick that hears them.
static void one_frame() {
    pump_input();
    if (!g_engine->step())
        std::fprintf(stderr, "the engine ran no tick\n");
}

static void key(SDL_EventType type, SDL_Scancode code) {
    SDL_Event e{};
    e.type = type;
    e.key.type = type;
    e.key.scancode = code;
    if (!SDL_PushEvent(&e))
        std::fprintf(stderr, "SDL_PushEvent: %s\n", SDL_GetError());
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
    mouse_button(SDL_EVENT_MOUSE_BUTTON_DOWN, button, x, y);
    mouse_button(SDL_EVENT_MOUSE_BUTTON_UP, button, x, y);
}

static void motion(int x, int y) {
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_MOTION;
    event.motion.x = x;
    event.motion.y = y;
    SDL_PushEvent(&event);
}

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            std::fprintf(stderr, "FAIL %d %s\n", __LINE__, #expr);                                 \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

static bool relative_mouse_active() {
    int count = 0;
    auto windows = SDL_GetWindows(&count);
    bool active = count == 1 && SDL_GetWindowRelativeMouseMode(windows[0]);
    SDL_free(windows);
    return active;
}

/** A frame of 640 by 480 on a target the host device creates when the first present replays its
 *  queue. The target is queued once and every later present shows it again. */
static Frame test_frame() {
    constexpr int kWidth = 640, kHeight = 480;
    constexpr uint32_t kTarget = 1;
    static bool queued = false;
    if (!queued) {
        dfs::sys::GpuList list;
        list.create_target(kTarget, {kWidth, kHeight}, false);
        dfs::sys::gpu_enqueue(std::move(list));
        queued = true;
    }
    Frame frame{};
    frame.display.target = kTarget;
    frame.display.source = {0, 0, kWidth, kHeight};
    frame.size = {kWidth, kHeight};
    return frame;
}

static int gameplay_input() {
    configure({[] { return OptionsContext::Unavailable; }, nullptr, 0, mc_set_slots, nullptr});
    SDL_Event focus{};
    focus.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
    SDL_PushEvent(&focus);
    SDL_VirtualJoystickDesc desc{};
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    const auto device = SDL_AttachVirtualJoystick(&desc);
    CHECK(device != 0 && SDL_IsGamepad(device));
    auto *stick = SDL_OpenJoystick(device);
    CHECK(stick);
    one_frame();
    CHECK(relative_mouse_active());
    static OptionsContext current;
    for (auto context :
         {OptionsContext::Unavailable, OptionsContext::Main, OptionsContext::Pause}) {
        current = context;
        configure({[] { return current; }, nullptr, 0, mc_set_slots, nullptr});
        key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_F1);
        one_frame();
        CHECK(!pad_suppressed());
        key(SDL_EVENT_KEY_UP, SDL_SCANCODE_F1);
        SDL_SetJoystickVirtualButton(stick, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, 1);
        SDL_SetJoystickVirtualButton(stick, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, 1);
        one_frame();
        CHECK(!pad_suppressed() && pad_held(0) == 0x0300);
        SDL_SetJoystickVirtualButton(stick, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, 0);
        SDL_SetJoystickVirtualButton(stick, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, 0);
        one_frame();
    }
    current = OptionsContext::Unavailable;
    SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_LEFTX, 32767);
    SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_LEFTY, -32768);
    SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_RIGHTX, -32768);
    SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_RIGHTY, 32767);
    SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, -8000);
    SDL_SetJoystickVirtualButton(stick, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, 1);
    one_frame();
    CHECK(pad_held(0) == 0x0900);
    // The move stick sits in a corner, which the engine cuts back to the circle.
    CHECK(pad_input(0).axes[0] == 0 && pad_input(0).axes[1] == 255 && pad_input(0).axes[2] == 217 &&
          pad_input(0).axes[3] == 37);
    SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, -32768);
    SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 32767);
    SDL_SetJoystickVirtualButton(stick, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, 0);
    SDL_SetJoystickVirtualButton(stick, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, 1);
    one_frame();
    CHECK(pad_held(0) == 0x0600);
    SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, -32768);
    SDL_SetJoystickVirtualButton(stick, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, 0);
    SDL_SetJoystickVirtualButton(stick, SDL_GAMEPAD_BUTTON_SOUTH, 1);
    key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_A);
    key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_S);
    key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_R);
    mouse_button(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_LEFT, 0, 0);
    SDL_Event look{};
    look.type = SDL_EVENT_MOUSE_MOTION;
    look.motion.xrel = 32;
    look.motion.yrel = -32;
    SDL_PushEvent(&look);
    one_frame();
    CHECK(pad_held(0) == 0xc800);
    CHECK(pad_input(0).axes[0] == 255 && pad_input(0).axes[1] == 0 && pad_input(0).axes[2] == 0 &&
          pad_input(0).axes[3] == 255);
    SDL_CloseJoystick(stick);
    CHECK(SDL_DetachVirtualJoystick(device));
    key(SDL_EVENT_KEY_UP, SDL_SCANCODE_R);
    mouse_button(SDL_EVENT_MOUSE_BUTTON_UP, SDL_BUTTON_LEFT, 0, 0);
    mouse_button(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_RIGHT, 0, 0);
    SDL_Event wheel{};
    wheel.type = SDL_EVENT_MOUSE_WHEEL;
    for (int direction : {1, -1}) {
        wheel.wheel.y = direction;
        SDL_PushEvent(&wheel);
        one_frame();
        CHECK(pad_held(0) == (direction > 0 ? 0x0500 : 0x0600));
        one_frame();
        CHECK(pad_held(0) == 0x0400);
    }
    focus.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    SDL_PushEvent(&focus);
    one_frame();
    CHECK(!pad_held(0) && !relative_mouse_active());
    focus.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
    SDL_PushEvent(&focus);
    one_frame();
    CHECK(!pad_held(0) && relative_mouse_active());
    mouse_button(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_LEFT, 0, 0);
    one_frame();
    CHECK(pad_held(0) == 0x0800);
    return 0;
}

int main() {
    // The menu saves remapped controls. Never load them into a later test.
    auto path = (std::filesystem::current_path() / "window-input-XXXXXX").string();
    if (!mkdtemp(path.data()))
        return 2;
    struct Profile {
        std::filesystem::path root;
        ~Profile() {
            std::filesystem::remove_all(root);
        }
    } profile_dir{path};
    if (SDL_setenv_unsafe("XDG_DATA_HOME", path.c_str(), 1) != 0)
        return 2;

    CHECK(dfs::sys::audio_open(48000, [](int16_t *samples, size_t frames) {
        std::fill_n(samples, frames * 2, int16_t{});
    }));
    dfs::sys::audio_close();

    // The dummy video driver has no OS focus for virtual joystick events.
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (!SDL_Init(SDL_INIT_EVENTS | SDL_INIT_GAMEPAD))
        return 2;
    // Input needs an engine, and a missing one fails at once.
    bool refused = false;
    try {
        pump_input();
    } catch (const std::logic_error &) {
        refused = true;
    }
    CHECK(refused);
    const auto engine = std::make_shared<dfs::Engine>(dfs::sys::preferences() / "user");
    engine->add_plugin(MOTECH_PLUGIN_INPUT, "input", host_input().api());
    engine->boot("window_input", input_mod());
    use_engine(engine);
    g_engine = engine;
    // A console bind takes its key before the game sees it.
    CHECK(engine->exec("bind f1 \"s_volume 0.50\""));
    key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_W);
    key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_SPACE);
    one_frame();
    int fail =
        !(pad_input(0).axes[3] == 0 && pad_input(0).axes[2] == 128 && (pad_held(0) & (1u << 14)));
    key(SDL_EVENT_KEY_UP, SDL_SCANCODE_SPACE);
    key(SDL_EVENT_KEY_UP, SDL_SCANCODE_W);
    key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_D);
    key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_I);
    key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_L);
    key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_UP);
    one_frame();
    fail |= !(pad_input(0).axes[2] == 255 && pad_input(0).axes[3] == 128 &&
              pad_input(0).axes[0] == 255 && pad_input(0).axes[1] == 0 &&
              !(pad_held(0) & (1u << 14)) && (pad_held(0) & (1u << 4)));
    SDL_Event focus{};
    focus.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    SDL_PushEvent(&focus);
    one_frame();
    fail |= !(pad_input(0).axes[0] == 128 && pad_input(0).axes[1] == 128 &&
              pad_input(0).axes[2] == 128 && pad_input(0).axes[3] == 128 && pad_held(0) == 0);
    configure({[] { return OptionsContext::Main; }, [](uint64_t) { waited = true; }, 0,
               mc_set_slots, nullptr});
    CHECK(!display_open());
    present(test_frame());
    CHECK(display_open());
    CHECK(gameplay_input() == 0);
    // The f1 key that scenario pressed ran its bind.
    CHECK(std::string(engine->get("s_volume")) == "0.50" && engine->exec("unbind f1") &&
          engine->exec("s_volume 1"));
    configure({[] { return OptionsContext::Main; }, [](uint64_t) { waited = true; }, 0,
               mc_set_slots, nullptr, options_page});
    const struct {
        SDL_Scancode key;
        unsigned bit;
    } bindings[] = {
        {SDL_SCANCODE_TAB, 0},       {SDL_SCANCODE_ESCAPE, 3},     {SDL_SCANCODE_P, 3},
        {SDL_SCANCODE_UP, 4},        {SDL_SCANCODE_RIGHT, 5},      {SDL_SCANCODE_DOWN, 6},
        {SDL_SCANCODE_LEFT, 7},      {SDL_SCANCODE_Q, 8},          {SDL_SCANCODE_E, 9},
        {SDL_SCANCODE_RSHIFT, 10},   {SDL_SCANCODE_RCTRL, 11},     {SDL_SCANCODE_V, 12},
        {SDL_SCANCODE_C, 13},        {SDL_SCANCODE_BACKSPACE, 13}, {SDL_SCANCODE_RETURN, 14},
        {SDL_SCANCODE_KP_ENTER, 14}, {SDL_SCANCODE_SPACE, 14},     {SDL_SCANCODE_F, 15}};
    for (auto binding : bindings) {
        key(SDL_EVENT_KEY_DOWN, binding.key);
        one_frame();
        CHECK(pad_held(0) == (1u << binding.bit) && !relative_mouse_active());
        key(SDL_EVENT_KEY_UP, binding.key);
    }
    char *profile = SDL_GetPrefPath("TimeSplitters", "Recomp");
    if (!profile)
        return 3;
    const std::filesystem::path directory(profile);
    SDL_free(profile);
    page = OptionsContext::Main;
    key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_DOWN);
    key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_RETURN);
    key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_LEFT);
    // Escape on the dirty panel opens APPLY CHANGES? and Return confirms YES.
    key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_ESCAPE);
    key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_RETURN);
    // A second edit answered NO discards it and lands on the parent, so one Escape closes the menu.
    key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_RETURN);
    key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_LEFT);
    key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_ESCAPE);
    key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_DOWN);
    key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_RETURN);
    key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_ESCAPE);
    present(test_frame());
    CHECK(returns == 1 && page == OptionsContext::Unavailable);
    OptionsStore settings(std::make_shared<dfs::Engine>(directory / "user"));
    fail |= !settings.load().empty() || settings.effective().master != 95 || !pad_suppressed() ||
            !waited;

    // Start the pause scenario with a fresh SDL event batch.
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    waited = false;
    configure({[] { return OptionsContext::Pause; }, [](uint64_t) { waited = true; }, 0,
               mc_set_slots, nullptr, options_page});
    focus.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
    SDL_PushEvent(&focus);
    page = OptionsContext::Pause;
    // The 1280 by 896 drawable uses zoom 3 with a 30 pixel pause margin.
    motion(96, 150);
    click(SDL_BUTTON_RIGHT, 0, 150);
    click(SDL_BUTTON_LEFT, 96, 150);
    SDL_Event stick{};
    stick.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
    stick.gaxis.axis = SDL_GAMEPAD_AXIS_LEFTX;
    stick.gaxis.value = 20000;
    SDL_PushEvent(&stick);
    click(SDL_BUTTON_LEFT, 640, 117);
    motion(640, 117);
    SDL_Event dpad{};
    dpad.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN;
    dpad.gbutton.button = SDL_GAMEPAD_BUTTON_DPAD_DOWN;
    SDL_PushEvent(&dpad);
    click(SDL_BUTTON_LEFT, 640, 117);
    motion(640, 117);
    click(SDL_BUTTON_LEFT, 640, 117);
    // Right click on the dirty panel opens APPLY CHANGES? and a left click on YES applies.
    // The compact dialog spans 576 by 210 pixels centred at 352, 343, so YES sits at 400, 448.
    click(SDL_BUTTON_RIGHT, 96, 117);
    click(SDL_BUTTON_LEFT, 96, 117);
    click(SDL_BUTTON_LEFT, 400, 448);
    click(SDL_BUTTON_RIGHT, 96, 117);
    present(test_frame());
    CHECK(returns == 2 && page == OptionsContext::Unavailable);
    if (!settings.load().empty() || !waited || settings.effective().master != 90 ||
        settings.effective().music != 100) {
        std::fprintf(stderr, "Pause pointer scenario: menu ran %d, master %d, music %d\n", waited,
                     settings.effective().master, settings.effective().music);
        fail = 1;
    }
    // Capture through the live menu and sample the saved bindings without reopening the window.
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    auto press = [](SDL_Scancode scan) {
        key(SDL_EVENT_KEY_DOWN, scan);
        key(SDL_EVENT_KEY_UP, scan);
    };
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
    scroll.type = SDL_EVENT_MOUSE_WHEEL;
    scroll.wheel.y = -1;
    SDL_PushEvent(&scroll);
    for (int i = 0; i < 3; ++i)
        press(SDL_SCANCODE_UP);
    press(SDL_SCANCODE_RIGHT);
    press(SDL_SCANCODE_DOWN);
    capture();
    SDL_Event trigger{};
    trigger.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
    trigger.gaxis.axis = SDL_GAMEPAD_AXIS_LEFT_TRIGGER;
    trigger.gaxis.value = 10157; // one short of 31 percent
    SDL_PushEvent(&trigger);
    trigger.gaxis.axis = SDL_GAMEPAD_AXIS_RIGHT_TRIGGER;
    ++trigger.gaxis.value;
    SDL_PushEvent(&trigger);
    // Escape on the dirty Bindings panel opens APPLY CHANGES? and Return confirms YES.
    press(SDL_SCANCODE_ESCAPE);
    press(SDL_SCANCODE_RETURN);
    for (int i = 0; i < 2; ++i)
        press(SDL_SCANCODE_ESCAPE);
    present(test_frame());
    CHECK(returns == 3 && page == OptionsContext::Unavailable);
    CHECK(settings.load().empty());
    CHECK(settings.effective().bindings[0][0][0] == binding::mouse + SDL_BUTTON_MIDDLE);
    CHECK(settings.effective().bindings[0][1][0] == binding::wheel_down);
    CHECK(settings.effective().bindings[1][1][0] == binding::rt);
    configure({[] { return OptionsContext::Unavailable; }, nullptr, 0, mc_set_slots, nullptr});
    // Drain the closing key release and finish the menu's SDL event batch.
    one_frame();
    CHECK(!pad_suppressed() && !pad_held(0) && relative_mouse_active());
    mouse_button(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_MIDDLE, 0, 0);
    SDL_PushEvent(&scroll);
    one_frame();
    CHECK(pad_held(0) == 0x0203);

    // Duplicate SDL_EVENT_GAMEPAD_ADDED must not duplicate controller entries, and out-of-range
    // pad_info is safe.
    {
        CHECK(dfs::sys::pad_info(0).name.empty());
        CHECK(dfs::sys::pad_info(99).name.empty());
        SDL_VirtualJoystickDesc vdesc{};
        SDL_INIT_INTERFACE(&vdesc);
        vdesc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        vdesc.naxes = SDL_GAMEPAD_AXIS_COUNT;
        vdesc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        const auto vdev = SDL_AttachVirtualJoystick(&vdesc);
        CHECK(vdev != 0);
        one_frame();
        const int before = dfs::sys::pad_count();
        SDL_Event dup{};
        dup.type = SDL_EVENT_GAMEPAD_ADDED;
        dup.gdevice.which = vdev;
        SDL_PushEvent(&dup);
        one_frame();
        CHECK(dfs::sys::pad_count() == before);
        CHECK(SDL_DetachVirtualJoystick(vdev));
        one_frame();
    }

    // Audio open validates its inputs.
    CHECK(!dfs::sys::audio_open(0, nullptr));
    CHECK(!dfs::sys::audio_open(48000, nullptr));

    // Verify Shimmy portable CPU budget and low-end env hints via fake env hooks.
    {
        auto env_get = [](const char *name, void *ud) -> const char * {
            auto &env = *static_cast<std::map<std::string, std::string> *>(ud);
            auto it = env.find(name);
            return it == env.end() ? nullptr : it->second.c_str();
        };
        auto env_set = [](const char *name, const char *val, void *ud) -> bool {
            auto &env = *static_cast<std::map<std::string, std::string> *>(ud);
            env[name] = val;
            return true;
        };
        ShimmyCpuBudget low{};
        shimmy_runtime_compute_cpu_budget(4.0, 0.0, 0.5, &low);
        CHECK(low.is_low_end && low.recommended_workers == 1);
        std::map<std::string, std::string> env{{"LP_NUM_THREADS", "3"}};
        int applied = shimmy_runtime_apply_low_end_env_hints_with(&low, env_get, env_set, &env);
        CHECK(applied == 4);
        CHECK(env["LP_NUM_THREADS"] == "3");
        CHECK(env["OMP_NUM_THREADS"] == "1");
        CHECK(env["MESA_GLTHREAD"] == "false");

        ShimmyCpuBudget high{};
        shimmy_runtime_compute_cpu_budget(8.0, 4.0, 0.0, &high);
        CHECK(!high.is_low_end && high.recommended_workers == 3);
        std::map<std::string, std::string> high_env;
        CHECK(shimmy_runtime_apply_low_end_env_hints_with(&high, env_get, env_set, &high_env) == 0);
        CHECK(high_env.empty());
    }

    g_engine.reset();
    SDL_Quit();
    std::printf("window_input_test: %s\n", fail ? "failed" : "passed");
    return fail ? 1 : 0;
}
