// SPDX-License-Identifier: GPL-3.0-or-later
// Host input for the options menu and the game: the event pump, the pointer and the pad sampler.
#include "ui_public.h"
#include <algorithm>
#include <cstdlib>
#include <utility>

namespace dfs::ui {
using enum sys::EventType;
namespace {
constexpr unsigned kPlayers = 4;
constexpr size_t kMouseButtonSlots = 256;
constexpr int kLeftButton = 1;
constexpr int kRightButton = 3;
constexpr int kLeftTriggerAxis = 4;
constexpr int kRightTriggerAxis = 5;
constexpr int kTriggerDeadzonePercent = 12;
constexpr int kLastLeftStickAxis = 1;
constexpr unsigned kMotionAxes = 2;
constexpr int kPercentFull = 100;
constexpr uint16_t kRumbleFull = 65535;
constexpr uint16_t kRumbleLowStep = 257;
constexpr const char *kKeyboardDeviceName = "Keyboard and Mouse";

OptionsMenu *g_menu = nullptr;
OptionsSettings *g_store = nullptr;
std::array<uint32_t, kPlayers> g_menu_buttons{};
std::array<bool, binding::mouse> g_keys{};
int g_mouse_x = 0, g_mouse_y = 0;
std::array<bool, kMouseButtonSlots> g_mouse_buttons{};
bool g_wheel_up = false, g_wheel_down = false;
std::array<float, 2> g_mouse_look{};
bool g_walk = false;
MenuPointer g_pointer;
MenuDevices g_prompt_devices;
MenuPoint g_pointer_position{};
bool g_menu_focused = true;

/** What an event means to the menu: the navigation it asks for and the binding code it carries. */
struct Translated {
    OptionsKey key = OptionsKey::None;
    int code = 0;
};

/** The device lists a menu step may change, kept to see whether the prompts need a new look. */
struct DeviceSnapshot {
    std::array<int, kInputPlayers> devices;
    std::array<bool, kInputPlayers> plugged;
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

/** The one-based pad index a player uses, or zero for the keyboard. */
int player_controller(const TsOptions &options, unsigned player) {
    const int index =
        options.automatic != 0 ? static_cast<int>(player) + 1 : options.devices[player];
    return index > 0 && index <= sys::pad_count() ? index : 0;
}

/** Tells the prompt icons which pad each port holds. */
void sync_prompt_devices(const TsOptions &options) {
    for (unsigned port = 0; port < options.devices.size(); ++port) {
        const int index = options.plugged[port] ? player_controller(options, port) : 0;
        if (index == 0) {
            g_prompt_devices.assign(port, std::nullopt);
            continue;
        }
        const auto pad = sys::pad_info(index);
        g_prompt_devices.assign(port, MenuPad{pad.id, input_family(pad.type, pad.guid, pad.name)});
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
    return menu_layout(g_menu->page(), g_menu->style().full_screen, g_menu->selected(), width,
                       height);
}

/** Retargets the pointer at the menu as it stands and returns the layout it uses. */
MenuLayout sync_pointer() {
    const auto [width, height] = g_menu->open() ? sys::display().size : sys::Size{};
    const auto layout = current_menu_layout(width, height);
    g_pointer.target(layout, g_menu->page(), g_menu->selected(),
                     !g_menu->open() || g_menu->capturing() || !g_menu_focused);
    return layout;
}

/** Hands a motion, button or wheel event to the pointer over the menu. */
void pointer_event(const sys::Event &event, const MenuLayout &layout) {
    if (event.type != Motion && event.type != MouseDown && event.type != MouseUp &&
        event.type != Wheel) {
        return;
    }
    g_pointer_position = {static_cast<double>(event.x), static_cast<double>(event.y)};
    const auto [width, height] = sys::window_size();
    const auto point = layout.view.map(g_pointer_position, width, height);
    if (event.type == Motion) {
        g_pointer.motion(*g_menu, point, layout);
    } else if (event.type == Wheel) {
        g_pointer.wheel(*g_menu, event.dx, event.dy, point, layout);
    } else if (event.code == kLeftButton || event.code == kRightButton) {
        const auto button = event.code == kLeftButton ? PointerButton::Left : PointerButton::Right;
        g_pointer.button(*g_menu, button, event.type == MouseDown, point, layout);
    }
}

/** Shows the host cursor only where the menu asks for it and does not draw its own. */
void sync_cursor() {
    sys::cursor(g_pointer.visible() && g_store->effective().cursor == 0);
}

/** True while the game, not the menu, owns the mouse. */
bool gameplay_mouse(OptionsContext context) {
    return g_menu_focused && (g_menu == nullptr || !g_menu->open()) &&
           context == OptionsContext::Unavailable;
}

/** Forgets held mouse buttons, wheel clicks and motion. */
void clear_mouse() {
    g_mouse_buttons.fill(false);
    g_wheel_up = g_wheel_down = false;
    g_mouse_x = g_mouse_y = 0;
    g_mouse_look = {};
}

/** Follows focus and keyboard state. A quit event leaves the process. */
void track_focus_and_keys(const sys::Event &event) {
    if (event.type == Quit) {
        std::exit(0);
    }
    if (event.type == Focus) {
        g_menu_focused = true;
    }
    if (event.type == Blur) {
        g_menu_focused = false;
        g_keys.fill(false);
        clear_mouse();
    }
    if (g_menu_focused && (event.type == KeyDown || event.type == KeyUp) && event.code >= 0 &&
        event.code < binding::mouse) {
        g_keys[static_cast<size_t>(event.code)] = event.type == KeyDown;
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

/** Collects mouse motion, buttons and wheel clicks for the game while it owns the mouse. */
void collect_gameplay_mouse(const sys::Event &event, OptionsContext context, int code) {
    if (!gameplay_mouse(context)) {
        return;
    }
    if (event.type == Motion) {
        g_mouse_x += event.dx;
        g_mouse_y += event.dy;
    } else if ((event.type == MouseDown || event.type == MouseUp) && event.code >= 0 &&
               static_cast<size_t>(event.code) < g_mouse_buttons.size()) {
        g_mouse_buttons[static_cast<size_t>(event.code)] = event.type == MouseDown;
    }
    g_wheel_up |= code == binding::wheel_up;
    g_wheel_down |= code == binding::wheel_down;
}

/** Keeps the prompt icons current: new pad lists on a device change, keyboard prompts on use. */
void note_prompt_device(const sys::Event &event, const TsOptions &settings) {
    if (event.type == Devices || event.type == Remap) {
        sync_prompt_devices(settings);
    }
    if (event.type == KeyDown || event.type == MouseDown || event.type == Wheel ||
        event.type == Motion) {
        g_prompt_devices.keyboard_mouse();
    }
}

/** The trigger binding code of an axis event past the trigger threshold, or zero. */
int trigger_code(const sys::Event &event) {
    if (event.value <= binding::trigger_threshold) {
        return 0;
    }
    if (event.code == kLeftTriggerAxis) {
        return binding::lt;
    }
    return event.code == kRightTriggerAxis ? binding::rt : 0;
}

/** The dead zone in percent that applies to the axis of an event. */
int axis_deadzone(const sys::Event &event, const TsOptions &settings) {
    if (event.code >= kLeftTriggerAxis) {
        return kTriggerDeadzonePercent;
    }
    const bool left = event.code <= kLastLeftStickAxis;
    return left == (settings.stick_layout != 0) ? settings.look_deadzone : settings.move_deadzone;
}

/** Turns a pad axis event into a trigger code and shows the pad prompts when a stick moved. */
Translated translate_axis(const sys::Event &event, const TsOptions &settings) {
    Translated out;
    out.code = trigger_code(event);
    if (binding::axis(static_cast<int16_t>(event.value), axis_deadzone(event, settings)) != 0) {
        g_pointer.hide();
        g_prompt_devices.gamepad();
    }
    return out;
}

/** Turns a key press into a menu action and tracks the walk toggle while the menu is closed. */
Translated translate_key(const sys::Event &event) {
    Translated out;
    out.key = options_action(event.code);
    out.code = event.code;
    if (!g_menu->open() && event.code == binding::walk) {
        g_walk = !g_walk;
    }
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
    if (g_menu->take_quit()) {
        std::exit(0);
    }
    if (was_open) {
        g_keys.fill(false);
    }
    return was_open;
}

/** Takes one host event. True when the menu owned it so the game must not see the input. */
bool process_event(const sys::Event &event, OptionsContext context) {
    track_focus_and_keys(event);
    const int mouse_code = pointer_binding_code(event);
    collect_gameplay_mouse(event, context, mouse_code);
    if (event.type == Devices) {
        update_devices();
    }
    if (g_menu == nullptr) {
        return false;
    }
    const TsOptions &settings = g_store->effective();
    note_prompt_device(event, settings);
    const Translated input = translate_event(event, settings, mouse_code);
    pointer_lifecycle(event);
    const MenuLayout layout = sync_pointer();
    if (g_menu->open() && g_menu->capturing() && input.code != 0) {
        return feed_capture(input);
    }
    return step_menu(event, layout, input.key);
}

/** The held button mask of a pad with its analog triggers folded in as button bits. */
uint32_t controller_buttons(const sys::PadState &pad) {
    auto buttons = pad.buttons;
    if (pad.axes[kLeftTriggerAxis] > binding::trigger_threshold) {
        buttons |= 1u << binding::left_trigger;
    }
    if (pad.axes[kRightTriggerAxis] > binding::trigger_threshold) {
        buttons |= 1u << binding::right_trigger;
    }
    return buttons;
}

/** Polls the devices of one player and applies the bindings to the guest pad. */
void sample_player(const TsOptions &options, unsigned player) {
    const int pad = player_controller(options, player);
    const bool keyboard_active =
        options.automatic != 0 ? player == 0 : options.devices[player] == 0;
    const bool connected = options.plugged[player] && (keyboard_active || pad != 0);
    pad_host_player(player, connected);
    const auto state = sys::pad_state(pad);
    const uint32_t held = controller_buttons(state);
    g_menu_buttons[player] &= held;
    if (!connected) {
        return;
    }
    binding::Sample sample{g_keys,          g_mouse_buttons, g_mouse_look,
                           g_wheel_up,      g_wheel_down,    g_walk,
                           keyboard_active, pad != 0,        held & ~g_menu_buttons[player]};
    std::copy_n(state.axes.begin(), kStickAxisCount, sample.axes);
    binding::apply(options, sample);
}

/** Polls the mouse for the guest look vector and applies the relative mouse mode. */
void sample_mouse(const TsOptions &options, bool owned, OptionsContext context) {
    const int motion[kMotionAxes] = {std::exchange(g_mouse_x, 0), std::exchange(g_mouse_y, 0)};
    const bool use_mouse = !owned && gameplay_mouse(context);
    if (!use_mouse) {
        clear_mouse();
    }
    sys::relative_mouse(use_mouse && options.raw_input != 0);
    float look[kMotionAxes] = {g_mouse_look[0], g_mouse_look[1]};
    binding::mouse_motion(options, motion, use_mouse, look);
    g_mouse_look = {look[0], look[1]};
}

/** Samples every device into the guest pad, or only records menu held buttons while it is owned. */
void sample_pad(bool owned, OptionsContext context) {
    pad_host_clear();
    pad_host_suppress(owned);
    const auto &options = g_store != nullptr ? g_store->effective() : default_options();
    sample_mouse(options, owned, context);
    if (owned) {
        for (unsigned player = 0; player < kPlayers; ++player) {
            g_menu_buttons[player] =
                controller_buttons(sys::pad_state(player_controller(options, player)));
        }
        return;
    }
    for (unsigned player = 0; player < kPlayers; ++player) {
        sample_player(options, player);
    }
    g_wheel_up = g_wheel_down = false;
}

/** The rumble strength a menu vibrate test asks for, as the 16 bit amplitude of both motors. */
uint16_t vibrate_amplitude(int power) {
    return static_cast<uint16_t>(kRumbleFull * power / kPercentFull);
}

/** Sends a guest rumble request to the pad of a player at the configured power. */
void guest_rumble(unsigned player, uint8_t small, uint8_t large) {
    const TsOptions &options = g_store->effective();
    const int pad = player_controller(options, player);
    if (pad == 0 || options.rumble == 0) {
        return;
    }
    const auto low =
        static_cast<uint16_t>(kRumbleLowStep * large * options.rumble_power / kPercentFull);
    const auto high =
        static_cast<uint16_t>(small != 0 ? kRumbleFull * options.rumble_power / kPercentFull : 0);
    sys::rumble(pad, low, high);
}
} // namespace

void pump(OptionsContext context) {
    sys::Event event;
    bool owned = g_menu != nullptr && g_menu->open();
    while (sys::next_event(event, false)) {
        owned |= process_event(event, context);
    }
    sample_pad(owned, context);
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

void suppress() {
    sample_pad(true, OptionsContext::Unavailable);
}

InputFamily family() {
    return g_prompt_devices.menu_family();
}

std::optional<MenuPoint> cursor(const MenuLayout &layout) {
    if (g_pointer.visible() && g_store->effective().cursor != 0) {
        const auto [w, h] = sys::window_size();
        if (layout.view.map(g_pointer_position, w, h)) {
            return layout.view.drawable(g_pointer_position, w, h);
        }
    }
    return {};
}

void attach(OptionsMenu &menu, OptionsSettings &store) {
    g_menu = &menu;
    g_store = &store;
    g_menu->vibrate = [](int device, int power) -> std::string {
        const uint16_t amplitude = vibrate_amplitude(power);
        if (!sys::rumble(device, amplitude, amplitude)) {
            return "Vibration is unavailable";
        }
        return {};
    };
    pad_host_rumble(guest_rumble);
    update_devices();
    sync_prompt_devices(g_store->effective());
}
} // namespace dfs::ui
