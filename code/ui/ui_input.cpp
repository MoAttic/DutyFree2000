// SPDX-License-Identifier: GPL-3.0-or-later
// Host input for the options menu and the game: the event pump, the pointer and the pad sampler.
#include "client/in_events.h"
#include "ui_public.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <stdexcept>
#include <utility>
#include <vector>

namespace dfs::ui {
using enum sys::EventType;
namespace {
constexpr int kLeftButton = 1;
constexpr int kRightButton = 3;
constexpr int kLeftTriggerAxis = 4;
constexpr int kRightTriggerAxis = 5;
constexpr float kTriggerMoved = 0.12f;
constexpr int kLastLeftStickAxis = 1;
constexpr int kPercentFull = 100;
constexpr uint16_t kRumbleFull = 65535;
constexpr float kRumbleLowStep = 257.0f;
constexpr const char *kKeyboardDeviceName = "Keyboard";

OptionsMenu *g_menu = nullptr;
OptionsSettings *g_store = nullptr;
MoTechConsole *g_console = nullptr;
MenuPointer g_pointer;
MenuDevices g_prompt_devices;
MoTechPointerPoint g_pointer_position{};
bool g_menu_focused = true;
/** Whether the mouse was used last, which is when a menu of the game shows its cursor. */
bool g_mouse_awake = false;
/** The gamepads whose motion sensors run, zero for a player without one. */
using Sensing = std::vector<uint32_t>;
Sensing g_sensing;

/** What an event means to the menu: the navigation it asks for and the binding code it carries. */
struct Translated {
    OptionsKey key = OptionsKey::None;
    int code = 0;
};

/** The device lists a menu step may change, kept to see whether the prompts need a new look. */
struct DeviceSnapshot {
    std::vector<int> devices;
    std::vector<bool> plugged;
    int automatic;

    /** Captures the lists from the options. */
    explicit DeviceSnapshot(const TsOptions &options)
        : devices(options.devices), plugged(options.plugged), automatic(options.automatic) {}
    /** True when the options now hold different lists. */
    bool differs(const TsOptions &options) const {
        return devices != options.devices || plugged != options.plugged ||
               automatic != options.automatic;
    }
};

/** The options in force before a store attaches: the defaults, built on first use. */
const TsOptions &default_options() {
    static const TsOptions options;
    return options;
}

/** The one-based pad index a player uses, or zero for the keyboard and for no seat. */
int player_controller(const TsOptions &options, unsigned player) {
    if (player >= options.devices.size()) {
        return 0;
    }
    const int index =
        options.automatic != 0 ? static_cast<int>(player) + 1 : options.devices[player];
    return index > 0 && index <= sys::pad_count() ? index : 0;
}

/** Tells the prompt icons which pad each port holds. */
void sync_prompt_devices(const TsOptions &options) {
    for (unsigned port = 0; port < options.devices.size(); ++port) {
        const int index = options.seat_plugged(port) ? player_controller(options, port) : 0;
        if (index == 0) {
            g_prompt_devices.assign(port, std::nullopt);
            continue;
        }
        const auto pad = sys::pad_info(index);
        g_prompt_devices.assign(port, MenuPad{pad.id, pad.family});
    }
}

/** Gives the menu the names of the keyboard and every plugged pad. */
void update_devices() {
    if (g_menu == nullptr) {
        return;
    }
    std::vector<std::string> names{kKeyboardDeviceName};
    for (int i = 1; i <= sys::pad_count(); ++i) {
        names.push_back(sys::pad_info(i).name);
    }
    g_menu->devices(std::move(names));
}

/** The layout of the current menu page in an output of the given size. */
MenuLayout current_menu_layout(int width, int height) {
    return menu_layout(g_menu->part(), g_menu->selected(), width, height);
}

/** The picture inside a surface, which is where the menu is drawn. */
sys::Rect menu_area(sys::Size surface) {
    return sys::fit_output(surface, g_store->effective().widescreen != 0);
}

/** Retargets the pointer at the menu as it stands and returns the layout it uses. */
MenuLayout sync_pointer() {
    const sys::Rect area = menu_area(g_menu->open() ? sys::display().size : sys::Size{});
    const auto layout = current_menu_layout(area.w, area.h);
    g_pointer.target(layout, g_menu->page(), g_menu->selected(),
                     !g_menu->open() || g_menu->capturing() || !g_menu_focused);
    return layout;
}

/** The size of the window as the upright picture has it. */
static sys::Size upright_window() {
    return sys::turned_size(sys::window_size(), sys::screen_turns());
}

/** Where a place in the window on the glass lies on the upright picture. */
static MoTechOrientationPoint upright_place(float x, float y) {
    const sys::Size glass = sys::window_size();
    MoTechOrientationPoint place{};
    if (motech_orientation_point(sys::screen_turns(),
                                 {static_cast<float>(glass.w), static_cast<float>(glass.h)}, {x, y},
                                 &place) != MOTECH_OK) {
        throw std::logic_error("No such place on the turned picture");
    }
    return place;
}

/** Hands a motion, button or wheel event to the pointer over the menu. */
void pointer_event(const sys::Event &event, const MenuLayout &layout) {
    const bool not_button = event.type != MouseDown && event.type != MouseUp;
    if (event.type != Motion && not_button && event.type != Wheel) {
        return;
    }
    const sys::Rect area = menu_area(upright_window());
    const auto place = upright_place(static_cast<float>(event.x), static_cast<float>(event.y));
    g_pointer_position = {place.x - static_cast<float>(area.x),
                          place.y - static_cast<float>(area.y)};
    const auto point = layout.map(g_pointer_position, area.w, area.h);
    if (event.type == Motion) {
        g_pointer.motion(*g_menu, point, layout);
    } else if (event.type == Wheel) {
        g_pointer.wheel(*g_menu, static_cast<int>(event.dx), static_cast<int>(event.dy), point,
                        layout);
    } else if (event.code == kLeftButton || event.code == kRightButton) {
        const auto button = event.code == kLeftButton ? PointerButton::Left : PointerButton::Right;
        g_pointer.button(*g_menu, button, event.type == MouseDown, point, layout);
    }
}

/** The sheet of the cursor the menu draws, or null when the cursor of the system shows. */
const sys::MenuImage *own_cursor() {
    const int style = g_store->effective().cursor;
    return style == kCursorNone ? nullptr : sys::menu_cursor(style);
}

/** Shows the host cursor only where the menu asks for it and does not draw its own. */
void sync_cursor() {
    sys::cursor(g_pointer.visible() && own_cursor() == nullptr);
}

/** True while the console is open. */
bool console_up() {
    return g_console != nullptr && motech_console_is_open(g_console);
}

/** Closes the console for a screen that takes the devices. */
void close_console() {
    if (console_up()) {
        motech_console_set_open(g_console, false);
        sys::text_input(false);
    }
}

/** True while the game captures the mouse: the window has the focus, the console is closed and no
 *  menu of the host or the guest shows. */
bool gameplay_mouse(OptionsContext context) {
    const MoTechCaptureInput facts{true,
                                   g_menu_focused,
                                   g_menu != nullptr && g_menu->open(),
                                   console_up(),
                                   context != OptionsContext::Unavailable,
                                   false};
    return motech_look_capture_decide(&facts).capture_relative;
}

/** Follows the focus. A quit event leaves the process. */
void track_focus(const sys::Event &event) {
    if (event.type == Quit) {
        std::exit(0);
    }
    if (event.type == Focus) {
        g_menu_focused = true;
    }
    if (event.type == Blur) {
        g_menu_focused = false;
        host_input().release_all();
    }
    const bool focus_changed = event.type == Focus || event.type == Blur;
    if (g_store != nullptr && focus_changed) {
        g_store->focus_audio(g_menu_focused);
    }
}

/** The binding code a mouse button or wheel event stands for, or zero. */
int pointer_binding_code(const sys::Event &event) {
    if (event.type == MouseDown) {
        return binding::mouse + event.code;
    }
    if (event.type == Wheel && event.dy != 0) {
        return event.dy > 0 ? binding::wheel_up : binding::wheel_down;
    }
    return 0;
}

/** Reports an event that the menu left alone to the Input plugin. */
void report_to_game(const sys::Event &event, OptionsContext context) {
    HostInput &input = host_input();
    const bool keyed = event.type == KeyDown || event.type == KeyUp;
    // A held console key must not toggle again once its first press is forgotten.
    const bool held_toggle =
        event.repeat && g_store != nullptr && event.code == g_store->effective().console_key;
    if (g_menu_focused && keyed && !held_toggle) {
        input.key(event.code, event.type == KeyDown);
    }
    if (!gameplay_mouse(context)) {
        return;
    }
    if (event.type == Motion) {
        MoTechOrientationPoint moved{};
        if (motech_orientation_delta(sys::screen_turns(), {event.dx, event.dy}, &moved) ==
            MOTECH_OK) {
            input.motion(moved.x, moved.y);
        }
    } else if (event.type == MouseDown || event.type == MouseUp) {
        input.mouse_button(event.code, event.type == MouseDown);
    } else if (event.type == Wheel && event.dy != 0) {
        input.wheel(event.dy > 0);
    }
}

/** Keeps the prompt icons current: new pad lists on a device change, keyboard prompts on use. */
void note_prompt_device(const sys::Event &event, const TsOptions &settings) {
    if (event.type == Devices || event.type == Remap) {
        sync_prompt_devices(settings);
    }
    if (event.type == Motion || event.type == MouseDown || event.type == Wheel) {
        g_mouse_awake = true;
    } else if (event.type == KeyDown || event.type == Button) {
        g_mouse_awake = false;
    }
    const bool pressed = event.type == KeyDown || event.type == MouseDown;
    if (pressed || event.type == Wheel || event.type == Motion) {
        g_prompt_devices.keyboard_mouse();
    }
}

/** The trigger binding code of an axis event that presses a trigger, or zero. */
int trigger_code(const sys::Event &event) {
    if (event.code < kLeftTriggerAxis ||
        !binding::trigger_down(static_cast<int16_t>(event.value), false)) {
        return 0;
    }
    return event.code == kLeftTriggerAxis ? binding::lt : binding::rt;
}

/** True when an axis event leaves the dead zone the options set for its stick. */
bool axis_moved(const sys::Event &event, const TsOptions &settings) {
    const float at = binding::axis_position(static_cast<int16_t>(event.value));
    if (event.code >= kLeftTriggerAxis) {
        return at > kTriggerMoved;
    }
    const MoTechSeatTuning tune = binding::tuning(settings);
    const bool left = event.code <= kLastLeftStickAxis;
    const bool looks = left == (settings.stick_layout != 0);
    return (looks ? motech_seat_look_shape(&tune, at, 0.0f) : motech_seat_move(&tune, at, 0.0f))
               .x != 0.0f;
}

/** Turns a pad axis event into a trigger code and shows the pad prompts when a stick moved. */
Translated translate_axis(const sys::Event &event, const TsOptions &settings) {
    Translated out;
    out.code = trigger_code(event);
    if (axis_moved(event, settings)) {
        g_pointer.hide();
        g_prompt_devices.gamepad();
        g_mouse_awake = false;
    }
    return out;
}

/** Turns a key press into a menu action and a binding code. */
Translated translate_key(const sys::Event &event) {
    Translated out;
    out.key = options_action(event.code);
    out.code = event.code;
    return out;
}

/** Turns a pad button press into a menu action and a pad binding code. */
Translated translate_button(const sys::Event &event) {
    g_pointer.hide();
    g_prompt_devices.gamepad();
    Translated out;
    out.code = binding::pad + event.code;
    out.key = options_action(out.code);
    return out;
}

/** What the menu should see for an event, given the code the mouse already stands for. */
Translated translate_event(const sys::Event &event, const TsOptions &settings, int mouse_code) {
    if (event.type == KeyDown && !event.repeat) {
        return translate_key(event);
    }
    if (event.type == Button) {
        return translate_button(event);
    }
    Translated out;
    out.code = mouse_code;
    if (event.type == Axis) {
        const Translated axis = translate_axis(event, settings);
        out.code = axis.code != 0 ? axis.code : mouse_code;
    }
    return out;
}

/** Hides or cancels the pointer for the events that make its position meaningless. */
void pointer_lifecycle(const sys::Event &event) {
    if (event.type == KeyDown || event.type == Leave) {
        g_pointer.hide();
    }
    if (event.type == Devices || event.type == Resize) {
        g_pointer.cancel();
    }
}

/** Feeds a binding code to a menu that is waiting for one. Always owns the event. */
bool feed_capture(const Translated &input) {
    if (g_menu->binding_scheme() == static_cast<int>(input.code >= binding::pad)) {
        g_menu->capture(input.code);
    } else if (input.key == OptionsKey::Back) {
        g_menu->step(input.key);
    }
    sync_pointer();
    sync_cursor();
    return true;
}

/** Steps the menu with the action of an event. True when the menu was open for it. */
bool step_menu(const sys::Event &event, const MenuLayout &layout, OptionsKey key) {
    const bool was_open = g_menu->open();
    const DeviceSnapshot before(g_store->effective());
    if (was_open) {
        pointer_event(event, layout);
    }
    g_menu->step(key);
    const TsOptions &applied = g_store->effective();
    if (before.differs(applied)) {
        sync_prompt_devices(applied);
    }
    sync_pointer();
    sync_cursor();
    return was_open;
}

/** Shows an event to the menu. True when the menu owned it so the game must not see the input. */
bool menu_event(const sys::Event &event) {
    if (g_menu == nullptr) {
        return false;
    }
    const TsOptions &settings = g_store->effective();
    note_prompt_device(event, settings);
    const Translated input = translate_event(event, settings, pointer_binding_code(event));
    pointer_lifecycle(event);
    const MenuLayout layout = sync_pointer();
    if (g_menu->open() && g_menu->capturing() && input.code != 0) {
        return feed_capture(input);
    }
    return step_menu(event, layout, input.key);
}

/** True for an event that an open console keeps from the menu. */
bool console_takes(const sys::Event &event) {
    constexpr std::array kTaken{KeyDown,   KeyUp,   Text,   Wheel, Motion,
                                MouseDown, MouseUp, Button, Axis};
    return std::ranges::find(kTaken, event.type) != kTaken.end();
}

/** Takes one host event. True when the menu owned it. */
bool process_event(const sys::Event &event, OptionsContext context) {
    if (event.type == Sensor) {
        host_input().sensor(event.reading);
        return false;
    }
    track_focus(event);
    if (event.type == Devices) {
        update_devices();
    }
    if (g_menu != nullptr && g_menu->open()) {
        close_console();
    }
    if (console_up() && console_takes(event)) {
        console_input(g_console, event, g_store->effective().console_key);
        // The engine still hears the keys, since the console key closes it there.
        report_to_game(event, context);
        return false;
    }
    const bool owned = menu_event(event);
    if (!owned) {
        report_to_game(event, context);
    }
    return owned;
}

/** Reads a gamepad, counted from zero, with its analog triggers folded in as buttons. */
PadSnapshot read_gamepad(int index, uint32_t before) {
    const auto state = sys::pad_state(index + 1);
    PadSnapshot out{state.buttons, {}};
    std::copy_n(state.axes.begin(), out.axes.size(), out.axes.begin());
    const auto fold = [&](int axis, int button) {
        const uint32_t bit = 1u << static_cast<unsigned>(button);
        if (binding::trigger_down(state.axes[static_cast<size_t>(axis)], (before & bit) != 0u)) {
            out.buttons |= bit;
        }
    };
    fold(kLeftTriggerAxis, binding::left_trigger);
    fold(kRightTriggerAxis, binding::right_trigger);
    return out;
}

/** Reads every gamepad. The last readings give the triggers their hysteresis. */
const std::vector<PadSnapshot> &read_gamepads() {
    static std::vector<PadSnapshot> pads;
    pads.resize(static_cast<size_t>(sys::pad_count()));
    for (size_t i = 0; i < pads.size(); ++i) {
        pads[i] = read_gamepad(static_cast<int>(i), pads[i].buttons);
    }
    return pads;
}

/** The devices the options give each player. */
binding::Assignment assignment(const TsOptions &options) {
    binding::Assignment out(options.devices.size());
    for (unsigned player = 0; player < out.size(); ++player) {
        const int gamepad = player_controller(options, player) - 1;
        const bool keyboard = options.automatic != 0 ? player == 0 : options.devices[player] == 0;
        const bool driven = keyboard || gamepad >= 0;
        out[player] = {options.seat_plugged(player) && driven, keyboard, gamepad,
                       sys::pad_id(gamepad + 1)};
    }
    return out;
}

/** Runs the motion sensors of these gamepads and stops the others. A gamepad without a gyro
 *  refuses, and then it sends no reading. */
void run_sensors(const Sensing &wanted) {
    const MoTechInputApi &api = host_input().api();
    const auto switch_missing = [&api](const Sensing &from, const Sensing &in, bool enabled) {
        for (const uint32_t id : from) {
            if (id != 0 && std::ranges::find(in, id) == in.end()) {
                (void)api.set_sensor_enabled(api.self, id, enabled);
            }
        }
    };
    switch_missing(g_sensing, wanted, false);
    switch_missing(wanted, g_sensing, true);
    g_sensing = wanted;
}

/** The gamepads that the options let turn a view by motion. */
Sensing sensing_pads(const TsOptions &options, const binding::Assignment &devices) {
    Sensing out(devices.size());
    for (size_t player = 0; player < out.size(); ++player) {
        if (options.gyro_mode != MOTECH_GYRO_OFF && devices[player].connected) {
            out[player] = devices[player].sensor;
        }
    }
    return out;
}

/** Hands the motion readings of the frame to the players. */
void read_sensors(binding::Pads &pads) {
    const MoTechInputApi &api = host_input().api();
    MoTechSensorEvent reading{};
    while (api.poll_sensor(api.self, &reading) == 1) {
        pads.sense(reading);
    }
}

/** Reports what every gamepad does now to the Input plugin. */
void send_gamepads() {
    const auto &gamepads = read_gamepads();
    for (size_t i = 0; i < gamepads.size(); ++i) {
        host_input().gamepad(i, gamepads[i]);
    }
}

/** Takes every host event that waits. True when the menu owned one. */
bool take_events(OptionsContext context) {
    sys::Event event;
    bool owned = false;
    while (sys::next_event(event, false)) {
        owned |= process_event(event, context);
    }
    return owned;
}

/** Takes the devices away from the guest while the menu owns them. */
void hold_pads() {
    run_sensors({});
    pad_host_clear();
    pad_host_suppress(true);
    sys::relative_mouse(false);
    host_input().mute(read_gamepads());
    binding::pads().release();
}

/** Sends what the devices did through the engine. The guest pads are written when the next tick has
 *  heard it. */
void write_pads(OptionsContext context, bool playing, const std::function<void()> &drain) {
    pad_host_clear();
    pad_host_suppress(false);
    const auto &options = g_store != nullptr ? g_store->effective() : default_options();
    HostInput &input = host_input();
    binding::Pads &pads = binding::pads();
    const bool use_mouse = gameplay_mouse(context);
    if (!use_mouse) {
        input.release_mouse();
    }
    // A menu or title screen of the game keeps the cursor free and shows it once the mouse moves.
    sys::relative_mouse(use_mouse && playing && options.raw_input != 0);
    sys::cursor(!playing && g_mouse_awake);
    const binding::Assignment devices = assignment(options);
    run_sensors(sensing_pads(options, devices));
    if (pads.bind(options, devices)) {
        input.replay();
    }
    const bool was_up = console_up();
    send_gamepads();
    pads.begin_frame();
    drain();
    read_sensors(pads);
    if (!console_up()) {
        pads.present_later(options, use_mouse);
    } else {
        if (!was_up) {
            // The console eats every release from here on, so nothing stays held for the game.
            input.mute(read_gamepads());
            pads.release();
            (void)pads.bind(options, devices);
        }
        pad_host_suppress(true);
    }
    input.end_frame();
}

/** The rumble strength a menu vibrate test asks for, as the 16 bit amplitude of both motors. */
uint16_t vibrate_amplitude(int power) {
    return static_cast<uint16_t>(kRumbleFull * power / kPercentFull);
}

/** Sends a guest rumble request to the pad of a player at the configured power. */
void guest_rumble(unsigned player, uint8_t small, uint8_t large) {
    const TsOptions &options = g_store->effective();
    const int pad = player_controller(options, player);
    const MoTechSeatTuning tune = binding::tuning(options);
    const float level = motech_seat_rumble(&tune);
    if (pad == 0 || level == 0.0f) {
        return;
    }
    const auto low = static_cast<uint16_t>(kRumbleLowStep * static_cast<float>(large) * level);
    const auto high =
        static_cast<uint16_t>(small != 0 ? static_cast<float>(kRumbleFull) * level : 0.0f);
    sys::rumble(pad, low, high);
}
} // namespace

void pump(OptionsContext context, bool playing, const std::function<void()> &drain) {
    const bool menu_up = g_menu != nullptr && g_menu->open();
    if (take_events(context) || menu_up) {
        close_console();
        hold_pads();
    } else {
        write_pads(context, playing, drain);
    }
    sys::text_input(console_up());
}

void listen(OptionsContext context) {
    (void)take_events(context);
    send_gamepads();
    read_sensors(binding::pads());
}

void wait(OptionsContext context) {
    sys::Event event;
    if (sys::next_event(event, true)) {
        if (event.type != Timeout) {
            process_event(event, context);
        }
    } else {
        g_menu->close();
        sync_pointer();
        sync_cursor();
    }
}

/** Where the mouse of an event points in the layout of the support screen. */
static std::optional<MoTechPointerPoint> support_point(const sys::Event &event,
                                                       const MenuLayout &layout) {
    const sys::Rect area = menu_area(upright_window());
    const auto place = upright_place(static_cast<float>(event.x), static_cast<float>(event.y));
    return layout.map({place.x - static_cast<float>(area.x), place.y - static_cast<float>(area.y)},
                      area.w, area.h);
}

/** Hands a touch to the support screen, the one screen that takes it. */
static void support_touch(SupportScreen &screen, const sys::Event &event) {
    const sys::Size glass = sys::window_size();
    const sys::Rect area = menu_area(upright_window());
    const MenuLayout layout = support_layout(area.w, area.h);
    const auto place = upright_place(event.dx * static_cast<float>(glass.w),
                                     event.dy * static_cast<float>(glass.h));
    const float x = place.x - static_cast<float>(area.x);
    const float y = place.y - static_cast<float>(area.y);
    screen.touch(static_cast<uint64_t>(event.code), support_phase(event.type),
                 layout.map({x, y}, area.w, area.h), layout);
}

/** Hands one host event to the support screen. */
static void support_event(SupportScreen &screen, const sys::Event &event) {
    const TsOptions &settings = g_store->effective();
    note_prompt_device(event, settings);
    if (event.type == TouchDown || event.type == TouchUp || event.type == TouchCancel) {
        support_touch(screen, event);
        return;
    }
    if (event.type == Motion || event.type == MouseDown || event.type == MouseUp) {
        sys::cursor(true);
        const sys::Rect area = menu_area(upright_window());
        const MenuLayout layout = support_layout(area.w, area.h);
        const auto point = support_point(event, layout);
        if (event.type == MouseUp && event.code == kLeftButton) {
            screen.click(point, layout);
        } else {
            screen.hover(point, layout);
        }
        return;
    }
    const Translated input = translate_event(event, settings, 0);
    if (input.key != OptionsKey::None) {
        sys::cursor(false);
        screen.step(input.key);
    }
}

void wait(SupportScreen &screen) {
    close_console();
    sys::Event event;
    if (!sys::next_event(event, true)) {
        screen.dismiss();
    } else if (event.type != Timeout) {
        track_focus(event);
        if (event.type == Devices) {
            update_devices();
        }
        support_event(screen, event);
    }
}

void suppress() {
    hold_pads();
}

MoTechPromptFamily family() {
    return g_prompt_devices.menu_family();
}

std::optional<DrawnCursor> cursor(const MenuLayout &layout) {
    if (!g_pointer.visible()) {
        return {};
    }
    const sys::Rect area = menu_area(upright_window());
    const sys::MenuImage *sheet = own_cursor();
    const auto at = layout.map(g_pointer_position, area.w, area.h);
    return at && sheet != nullptr ? std::optional(DrawnCursor{*at, sheet}) : std::nullopt;
}

void attach(OptionsMenu &menu, OptionsSettings &store, MoTechConsole *console) {
    g_menu = &menu;
    g_store = &store;
    g_console = console;
    g_menu->vibrate = [](int device, int power) -> std::string {
        const uint16_t amplitude = vibrate_amplitude(power);
        if (!sys::rumble(device, amplitude, amplitude)) {
            return "Vibration is unavailable";
        }
        return {};
    };
    pad_host_rumble(guest_rumble);
    host_input().sensor_switch(sys::pad_sensors);
    update_devices();
    sync_prompt_devices(g_store->effective());
}
} // namespace dfs::ui
